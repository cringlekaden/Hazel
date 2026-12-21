// Adapted upstream Application: Scope lifetime and reentrant main-thread queue.
#include "hzpch.h"
#include "Hazel/Core/Application.h"

#include "Hazel/Core/Log.h"

#include "Hazel/Renderer/Renderer.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Project/ApplicationImage.h"
#include "Hazel/Scripting/ScriptEngine.h"

#include "Hazel/Core/Input.h"
#include "Hazel/Utils/PlatformUtils.h"
#include <stdexcept>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <charconv>
#include <thread>
#ifdef HZ_PLATFORM_MACOS
#include "Platform/macOS/Metal/MetalRendererAPI.h"
#include "Platform/macOS/Metal/MetalProof.h"
#endif

namespace Hazel {

	Application* Application::s_Instance = nullptr;

	Application::Application(const ApplicationSpecification& specification)
		: m_Specification(specification)
	{
		HZ_PROFILE_FUNCTION();

		if (s_Instance) throw std::logic_error("Application already exists");
        if (RenderCommand::IsConfigured()) throw std::logic_error("An existing graphics backend must finish shutdown before Application startup");

		s_Instance = this;
		try {
            // Embedded hosts can defer selection until startup. Resolve before creating a window.
            if (m_Specification.GraphicsAPI == RendererAPI::API::None) {
                const auto availability = RendererAPI::GetBackendAvailability();
                const auto request = m_Specification.RequestedBackend;
                if (RendererPolicy::SelectBackend(request, {}, availability) != RendererBackend::Metal)
                    throw std::runtime_error(RendererPolicy::BackendFailure(request, availability));
                m_Specification.GraphicsAPI = RendererAPI::API::Metal;
            }
            HZ_CORE_INFO("Renderer launch: requested {}{}, active {} (selected before window initialization)",
                         RendererPolicy::BackendName(m_Specification.RequestedBackend),
                         m_Specification.BackendCLIOverride ? " (CLI override)" : "",
                         m_Specification.GraphicsAPI == RendererAPI::API::Metal ? "Metal 4" : "Unavailable");
            RenderCommand::Configure(m_Specification.GraphicsAPI);
            if (m_Specification.RendererMode != RendererInitialization::Drawing && m_Specification.EnableImGui)
                throw std::invalid_argument("Presentation-only startup does not initialize ImGui drawing services");
            m_Specification.Resources = Resources::Defaults(m_Specification.Name, m_Specification.Resources);
            Resources::Configure(m_Specification.Resources);

			m_Window = Window::Create(WindowProps(specification.WindowTitle.empty() ?
                specification.Name : specification.WindowTitle));
            if (!specification.WindowTitle.empty()) {
                const auto& root = specification.ApplicationAssets;
                try {
                    if (specification.Icon.empty())
                        m_Window->SetIcon(ReadApplicationImage(Resources::Get().Root, "Brand/icon.png", true));
                    else
                        m_Window->SetIcon(ReadApplicationImage(root, specification.Icon, true));
                } catch (const std::exception& error) {
                    HZ_CORE_WARN("Keeping the installed icon. {}", error.what());
                }
                if (specification.ShowSplash) {
                    try {
                        bool banner = specification.SplashImage.empty();
                        auto image = banner ? ReadApplicationImage(Resources::Get().Root, "Brand/hero.png", false)
                                            : ReadApplicationImage(root, specification.SplashImage, false);
                        m_Window->ShowStartupImage(image, banner);
                        HZ_CORE_INFO("Startup splash: {}", banner ? "Hazel" : specification.SplashImage.generic_u8string());
                    } catch (const std::exception& error) {
                        HZ_CORE_WARN("Skipping startup splash. {}", error.what());
                    }
                }
            }
			m_Window->SetEventCallback(HZ_BIND_EVENT_FN(Application::OnEvent));
            m_Window->SetVSync(m_Specification.WindowVSync);
            HZ_CORE_INFO("Main-window requested swap interval: {} (submitted; driver/compositor timing unmeasured)",m_Specification.WindowVSync?1:0);

			Renderer::Init(m_Specification.Rendering, m_Specification.RendererMode);

			if (m_Specification.EnableImGui) {
                auto overlay = CreateScope<ImGuiLayer>();
                m_ImGuiLayer = overlay.get();
                PushOverlay(std::move(overlay));
            }
		} catch (...) {
			// Renderer initialization can throw (for example, a missing shader).
			// A failed constructor must release GPU owners before its native window,
			// cancel queued captures, and permit a later valid Application.
			ShutdownResources();
			throw;
		}
	}

	Application::~Application()
	{
		HZ_PROFILE_FUNCTION();
		ShutdownResources();
	}

	void Application::ShutdownResources()
	{
        m_ShuttingDown = true;
        m_BackgroundTick={};m_CloseRequest={};m_SmokeReadiness={};
        // Cancel pending captures while their renderer/context resources remain valid.
        std::vector<std::function<void()>> cancelled;
        {
            std::scoped_lock<std::mutex> lock(m_MainThreadQueueMutex);
            cancelled.swap(m_MainThreadQueue);
        }
        cancelled.clear();
		m_LayerStack.Clear();
        m_ImGuiLayer = nullptr;
		// Scene-owning layers stop their runtimes while CoreCLR is still alive.
		// Shutdown joins the filewatch producer before canceling its final work.
		ScriptEngine::Shutdown();
		{
			std::scoped_lock<std::mutex> lock(m_MainThreadQueueMutex);
			cancelled.swap(m_MainThreadQueue);
		}
		cancelled.clear();
        // Project caches now own textures: release them before the graphics context.
        if(auto project=Project::GetActive())project->ReleaseAssets();
        Project::SetActive(nullptr);
		Renderer::Shutdown();
        m_Window.reset();
        RenderCommand::Release();
        s_Instance = nullptr;
	}

	void Application::PushLayer(Scope<Layer> layer)
	{
		HZ_PROFILE_FUNCTION();

		m_LayerStack.PushLayer(std::move(layer));
	}

	void Application::PushOverlay(Scope<Layer> layer)
	{
		HZ_PROFILE_FUNCTION();

		m_LayerStack.PushOverlay(std::move(layer));
	}

	void Application::Close()
	{
		m_Running = false;
	}

    void Application::PresentProgress(const std::function<void()>& draw) {
        if(m_RenderingUI)throw std::logic_error("Loading presentation requires a completed UI frame");
        if(m_ImGuiLayer && !m_Minimized){m_ImGuiLayer->Begin();draw();m_ImGuiLayer->End();}
        m_Window->OnUpdate();
        m_LastFrameTime=Time::GetTime(); // Loading time is not a gameplay timestep.
    }

	void Application::SubmitToMainThread(const std::function<void()>& function)
	{
		std::scoped_lock<std::mutex> lock(m_MainThreadQueueMutex);

		m_MainThreadQueue.emplace_back(function);
	}

	void Application::OnEvent(Event& e)
	{
        if (m_ShuttingDown) return;
		HZ_PROFILE_FUNCTION();

		EventDispatcher dispatcher(e);
		dispatcher.Dispatch<WindowCloseEvent>(HZ_BIND_EVENT_FN(Application::OnWindowClose));
		dispatcher.Dispatch<WindowResizeEvent>(HZ_BIND_EVENT_FN(Application::OnWindowResize));

		for (auto it = m_LayerStack.rbegin(); it != m_LayerStack.rend(); ++it)
		{
			if (e.Handled)
				break;
			(*it)->OnEvent(e);
		}
	}

	void Application::Run() { RunLoop(0); }
    void Application::RunForSmokeTest() {
        const bool cycles = std::getenv("HAZEL_CAPTURE_TEMPORAL_CYCLES") &&
            std::getenv("HAZEL_CAPTURE_DRAWABLE_DIR") && std::getenv("HAZEL_CAPTURE_DRAWABLE_SEQUENCE");
        uint32_t frames = cycles ? 192 : 60;
        if (const char* value = std::getenv("HAZEL_SMOKE_FRAMES")) {
            const auto end = value + std::char_traits<char>::length(value);
            const auto result = std::from_chars(value, end, frames);
            if (result.ec != std::errc{} || result.ptr != end || frames < (cycles ? 192u : 60u) || frames > 1200)
                throw std::invalid_argument("HAZEL_SMOKE_FRAMES must extend the normal smoke window up to 1200 frames");
        }
        RunLoop(frames);
    }

    void Application::RunLoop(uint32_t smokeFrames)
	{
		HZ_PROFILE_FUNCTION();

		m_LastFrameTime = Time::GetTime();
        uint32_t renderedFrames = 0;
        bool smokeAccepted = false;
        const bool fixedCaptureStep=std::getenv("HAZEL_CAPTURE_DRAWABLE_DIR") && std::getenv("HAZEL_CAPTURE_DRAWABLE_SEQUENCE");
#ifdef HZ_PLATFORM_MACOS
        auto* captureBackend = fixedCaptureStep && smokeFrames && m_Specification.GraphicsAPI == RendererAPI::API::Metal
            ? &static_cast<MetalRendererAPI&>(RenderCommand::Backend()) : nullptr;
        uint64_t captureSubmissions = captureBackend ? captureBackend->Observe()->Snapshot().DrawableSubmissions : 0;
#endif
        const bool editorTrace = m_ImGuiLayer && m_Specification.GraphicsAPI == RendererAPI::API::Metal && std::getenv("HAZEL_METAL_TRACE");
        const auto initialDraws = RenderCommand::GetDrawSubmissionCount();
#ifdef HZ_PLATFORM_MACOS
        const auto smokeStart = std::chrono::steady_clock::now();
        const bool playerTrace = !m_ImGuiLayer && m_Specification.GraphicsAPI == RendererAPI::API::Metal &&
            std::getenv("HAZEL_METAL_TRACE") && std::getenv("HAZEL_PAVILION_AUDIT");
        const auto observer = (smokeFrames || playerTrace) && m_Specification.GraphicsAPI == RendererAPI::API::Metal
            ? static_cast<MetalRendererAPI&>(RenderCommand::Backend()).Observe() : nullptr;
        // Loading drawables can still present during the run. Discount all of them.
        const auto initialDrawables = observer ? observer->Snapshot().DrawableSubmissions : 0;
        const auto deadline = smokeStart + std::chrono::seconds(std::max(captureBackend ? 60u : 30u, smokeFrames / 15u));
        // Optional longer native host runs. Repeated displays of a path image
        // still count here. Qualification measures fresh frames separately.
        const char* required=std::getenv("HAZEL_REQUIRE_PATH_PRESENT");
        const auto pathPresentations=required ? std::max(1ul,std::strtoul(required,nullptr,10)) : 0ul;
#endif

		while (m_Running)
		{
			HZ_PROFILE_SCOPE("RunLoop");

#ifdef HZ_PLATFORM_MACOS
            if (smokeFrames && observer && std::chrono::steady_clock::now() > deadline) {
                const auto state = observer->Snapshot();
                const auto pending = captureBackend && !captureBackend->CaptureSlotAvailable()
                    ? std::string("waiting for a fixed-step capture slot")
                    : m_SmokeReadiness ? m_SmokeReadiness() : std::string{};
                throw std::runtime_error("Metal smoke timeout: " + (pending.empty() ?
                    std::string("waiting for positive presentations on a visible desktop") : pending) +
                    ", submitted " + std::to_string(state.Submitted) + ", completed " + std::to_string(state.Completed) +
                    ", displayed " + std::to_string(state.CompletedPresented) + ", path " + std::to_string(state.PathPresentations) +
                    ", zero timestamps " + std::to_string(state.ZeroPresentationTime));
            }
            // Fixed-step footage advances simulation once per submitted frame. Ordinary
            // presentation can skip a busy slot and must remain nonblocking.
            if (captureBackend && !captureBackend->CaptureSlotAvailable()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
#endif
			float time = Time::GetTime();
			Timestep timestep = fixedCaptureStep ? 1.f/30.f : time - m_LastFrameTime;
			m_LastFrameTime = time;

#ifdef HZ_PLATFORM_MACOS
            const auto tickStart = playerTrace ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
#endif
            ExecuteMainThreadQueue();
            if(m_BackgroundTick)m_BackgroundTick();
            if(!m_Running)break;

			if (!m_Minimized)
			{
                const auto renderStart = std::chrono::steady_clock::now();
				{
					HZ_PROFILE_SCOPE("LayerStack OnUpdate");

					for (auto& layer : m_LayerStack)
						layer->OnUpdate(timestep);
				}

                const auto uiStart = std::chrono::steady_clock::now();
				if (m_ImGuiLayer) {
                m_RenderingUI=true;
                m_ImGuiLayer->Begin();
				{
					HZ_PROFILE_SCOPE("LayerStack OnImGuiRender");

					for (auto& layer : m_LayerStack)
						layer->OnImGuiRender();
				}
				m_ImGuiLayer->End();
                m_RenderingUI=false;
                }
                if (editorTrace) std::printf("M5_EDITOR_CPU frame=%u render_ms=%.6f imgui_ms=%.6f\n", renderedFrames+1,
                    std::chrono::duration<double,std::milli>(uiStart-renderStart).count(),
                    std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-uiStart).count());
                ++renderedFrames;
			}

			m_Window->OnUpdate();
#ifdef HZ_PLATFORM_MACOS
            if (playerTrace) {
                const auto state = observer->Snapshot();
                std::printf("PLAYER_TICK tick=%u serial=%llu wall_ms=%.6f busy=%llu hidden=%llu unavailable=%llu native=%llu\n",
                    renderedFrames, (unsigned long long)state.Submitted,
                    std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-tickStart).count(),
                    (unsigned long long)state.SkippedBusy, (unsigned long long)state.SkippedHidden,
                    (unsigned long long)state.SkippedUnavailable, (unsigned long long)state.NativeBytes);
            }
            if (captureBackend && captureBackend->Observe()->Snapshot().DrawableSubmissions != ++captureSubmissions)
                throw std::runtime_error("Fixed-step capture lost a presentation submission");
#endif
            if (smokeFrames && renderedFrames >= smokeFrames) {
#ifdef HZ_PLATFORM_MACOS
                if (m_Specification.GraphicsAPI == RendererAPI::API::Metal) {
                    const auto proof = static_cast<MetalRendererAPI&>(RenderCommand::Backend()).Observe()->Snapshot();
                    if (proof.Errors) throw std::runtime_error("Metal smoke presentation failed: " + proof.Error);
                    // CPU layer ticks can outrun drawable admission. A smoke close
                    // must follow completed, positively presented GPU work.
                    // A warmup UI or blank drawable is not path evidence.
                    if (proof.CompletedPresented < initialDrawables + smokeFrames ||
                        proof.PathPresentations < pathPresentations || (m_SmokeReadiness && !m_SmokeReadiness().empty())) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        continue;
                    }
                }
#endif
                const auto draws = RenderCommand::GetDrawSubmissionCount() - initialDraws;
                if (!draws) throw std::runtime_error("Smoke test rendered no engine draw submissions");
                m_Window->RequestClose();
                if (m_Running) throw std::runtime_error("Smoke test close request was deferred or blocked; use a clean private project/profile");
                smokeAccepted = true;
                HZ_CORE_INFO("SMOKE: {} rendered frames minimum met; {} CPU layer ticks, {} engine draw submissions; normal close accepted", smokeFrames, renderedFrames, draws);
            }
		}
        if (smokeFrames && renderedFrames < smokeFrames)
            throw std::runtime_error("Application exited before completing smoke-test frames");
        if (smokeFrames && !smokeAccepted)
            throw std::runtime_error("Application exited before smoke-test completion/presentation acceptance");
	}

	bool Application::OnWindowClose(WindowCloseEvent&)
	{
        if(m_CloseRequest) {m_CloseRequest();return true;}
		m_Running = false;
		return true;
	}

	bool Application::OnWindowResize(WindowResizeEvent& e)
	{
		HZ_PROFILE_FUNCTION();

		if (e.GetWidth() == 0 || e.GetHeight() == 0)
		{
			m_Minimized = true;
			return false;
		}

		m_Minimized = false;
		Renderer::OnWindowResize(e.GetWidth(), e.GetHeight());

		return false;
	}

    void Application::ExecuteMainThreadQueue()
    {
        std::vector<std::function<void()>> queue;
        {
            std::scoped_lock<std::mutex> lock(m_MainThreadQueueMutex);
            queue.swap(m_MainThreadQueue);
        }
        // Execute outside the mutex: callbacks may enqueue work for the next frame.
        for (auto& function : queue) function();
    }

}
