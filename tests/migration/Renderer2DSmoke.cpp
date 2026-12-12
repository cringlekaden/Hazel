#include "../macos/CookedTextureChecks.h"
// Pixel/readback regression tests for the actual upstream Renderer2D pipelines.
#include "Hazel.h"
#include "../macos/Renderer2DParity.h"
#include "../macos/Renderer3DParity.h"
#include "../macos/ReflectionProbeQualification.h"
#include "../macos/MultiscatteringQualification.h"
#include "../macos/LocalLightingQualification.h"
#include "../macos/DirectionalShadowQualification.h"
#include "../macos/SpotShadowQualification.h"
#include "../macos/PointShadowQualification.h"
#include <fstream>
#include "Hazel/Scene/RuntimeSession.h"
#include "../macos/LoadedImages.h"
#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <atomic>
#ifdef HZ_PLATFORM_LINUX
#include <X11/Xlib.h>
// Xlib's global macro collides with the typed raster-state enum in IBL probes.
#undef None
#endif
#include <array>
#include <filesystem>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string_view>
#include <vector>
using namespace Hazel;
static void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
static glm::mat4 Transform(float x=0, float y=0, float size=1) {
    return glm::translate(glm::mat4(1),{x,y,0})*glm::scale(glm::mat4(1),{size,size,1});
}
struct Fixture {
    std::filesystem::path Directory=std::filesystem::temp_directory_path()/
        ("hazel-renderer2d-"+std::to_string(std::random_device{}()));
    Fixture() { Check(std::filesystem::create_directory(Directory),"Fixture isolation failed"); }
    ~Fixture() { std::error_code e; std::filesystem::remove_all(Directory,e); }
};
static Ref<Framebuffer> target;
static void Begin() {
    target->Bind(); glDisable(GL_DEPTH_TEST);
    RenderCommand::SetClearColor({0,0,0,0}); RenderCommand::Clear();
    target->ClearAttachment(1,-1); Renderer2D::ResetStats();
    Renderer2D::BeginScene(Camera(glm::mat4(1)),glm::mat4(1));
}
static void End() { Renderer2D::EndScene(); Check(glGetError()==GL_NO_ERROR,"Renderer2D OpenGL error"); }
static int ID(int x=64,int y=64) { return target->ReadPixel(1,x,y); }
static std::array<unsigned char,4> Color(int x=64,int y=64) {
    std::array<unsigned char,4> result{}; glReadBuffer(GL_COLOR_ATTACHMENT0);
    glReadPixels(x,y,1,1,GL_RGBA,GL_UNSIGNED_BYTE,result.data()); return result;
}
static std::size_t Pixels(int entity) {
    std::vector<int> ids(128*128); glReadBuffer(GL_COLOR_ATTACHMENT1);
    glReadPixels(0,0,128,128,GL_RED_INTEGER,GL_INT,ids.data()); glReadBuffer(GL_COLOR_ATTACHMENT0);
    return std::count(ids.begin(),ids.end(),entity);
}
#include "CanonicalColorChecks.h"
#include "DirectPBRChecks.h"
#include "IBLRenderingChecks.h"
#include "IBLSurfaceReferenceCLI.h"
#include "MultiscatteringChecks.h"
#include "IBLIntegrationProbe.h"
#include "GeometricNormalChecks.h"
#include "SelectionOutlineChecks.h"
#include "GlyphPageChecks.h"
#include "OrderedBatchChecks.h"
#include "TextCompositingChecks.h"
#include "TextEmphasisRenderChecks.h"
#include "TextOverflowRenderChecks.h"
#include "TypographyRenderProfile.h"
#include "LineCoverageProbe.h"
static void Primitives() {
    Begin(); Renderer2D::DrawQuad(Transform(),{1,0,0,1},42); End();
    GLint active;glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
    for(uint32_t unit=0;unit<Renderer::GetSettings().TextureSlots;++unit) {
        glActiveTexture(GL_TEXTURE0+unit);GLint binding=0;glGetIntegerv(GL_TEXTURE_BINDING_2D,&binding);
        Check(binding!=0,"Active quad sampler has no complete fallback texture");
    }
    glActiveTexture(active);
    Check(ID()==42 && Color()[0]>250 && Color()[1]<5,"Solid quad color/entity mismatch");
    Begin(); Renderer2D::DrawRotatedQuad(glm::vec3(0),{1,1},45,{0,1,0,1}); End();
    Check(Color(96,64)[1]>250 && Color(96,96)[1]<5,"Rotated quad footprint mismatch");
    Begin(); Renderer2D::DrawCircle(Transform(),{0,0,1,1},1,.005f,77); End();
    Check(ID()==77 && ID(90,90)==-1 && Color()[2]>250,"Circle picking/discard mismatch");
    Begin(); Renderer2D::DrawCircle(Transform(),{1,1,1,1},.15f,.005f,78); End();
    Check(ID()==-1 && ID(94,64)==78,"Circle ring thickness mismatch");
    Begin();Renderer2D::DrawCircle(Transform(),{1,1,1,0},1,.005f,78);End();Check(ID()==-1,"Zero-opacity circle wrote picking");
    Renderer2D::SetLineWidth(2);
    Begin(); Renderer2D::DrawLine({-.5f,0,0},{.5f,0,0},{1,1,0,1},79); End();
    Check(Pixels(79)==128 && ID(64,63)==79 && ID(64,62)==-1,
        "Two-pixel deterministic line color/entity footprint differs");
    Begin(); Renderer2D::DrawRect(Transform(),{1,1,1,1},80); End();
    Check(ID()==-1 && Pixels(80)>120,"Transformed rectangle footprint mismatch");
    Begin(); Renderer2D::DrawRect({0,0,0},{1,1},{1,1,1,1},81); End();
    Check(ID()==-1 && Pixels(81)>120,"Position rectangle footprint mismatch");
}
static void Textures() {
    TextureSpecification specification; specification.Width=2; specification.Height=2; specification.GenerateMips=false; specification.MinFilter=TextureFilter::Linear;
    auto texture=Texture2D::Create(specification);
    const std::array<unsigned char,16> texels{255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255};
    texture->SetData(texels.data(),texels.size());
    SpriteRendererComponent sprite; sprite.SetTexture(texture,2); sprite.Color={.5f,1,1,1};
    Begin(); Renderer2D::DrawSprite(Transform(),sprite,43); End();
    Check(ID(40,40)==43 && Color(40,56)[0]>=126 && Color(40,56)[0]<=129 &&
          Color(56,56)[1]>250 && Color(72,56)[0]>=126,"Sprite texture/tiling/tint mismatch");
    sprite.SetTexture(nullptr); sprite.Color={0,1,0,1};
    Begin(); Renderer2D::DrawSprite(Transform(),sprite,44); End();
    Check(ID()==44 && Color()[1]>250,"Untextured sprite mismatch");
    TextureSpecification single; single.GenerateMips=false; single.MinFilter=TextureFilter::Linear; auto white=Texture2D::Create(single);
    const unsigned whitePixel=0xffffffff; white->SetData(&whitePixel,sizeof(whitePixel));
    for(int variant=0;variant<4;++variant) {
        Begin();
        if(variant==0) Renderer2D::DrawQuad(glm::vec2(0),{1,1},white,2,{0,1,0,1});
        if(variant==1) Renderer2D::DrawQuad(glm::vec3(0),{1,1},white,2,{0,1,0,1});
        if(variant==2) Renderer2D::DrawRotatedQuad(glm::vec2(0),{1,1},45,white,2,{0,1,0,1});
        if(variant==3) Renderer2D::DrawRotatedQuad(glm::vec3(0),{1,1},45,white,2,{0,1,0,1});
        End(); Check(Color()[1]>250 && Color()[0]<5 && ID()==-1,"Position/rotated textured quad overload failed tint or default entity ID");
        if(variant>=2) Check(Color(96,64)[1]>250 && Color(96,96)[1]<5,"Rotated textured quad lost rotation");
        const auto stats=Renderer2D::GetStats();
        Check(stats.DrawCalls==1 && stats.QuadCount==1 && stats.GetTotalVertexCount()==4 && stats.GetTotalIndexCount()==6,"Published renderer statistics helpers changed");
    }
    const unsigned limit=std::min(32u,RenderCommand::GetMaxTextureSlots());
    std::vector<Ref<Texture2D>> textures;
    Begin();
    for (unsigned i=0;i<limit+1;++i) {
        TextureSpecification one; one.GenerateMips=false; one.MinFilter=TextureFilter::Linear;
        auto current=Texture2D::Create(one); const unsigned data=0xff00ff00;
        current->SetData(&data,sizeof(data)); textures.push_back(current);
        Renderer2D::DrawQuad(Transform(),current,1,glm::vec4(1),100+i);
    }
    End();
    // White reserves one slot: with a two-slot setting each unique texture
    // occupies its own batch. Larger tested capacities require two batches.
    const auto expectedBatches=(limit+1+(limit-2))/(limit-1);
    Check(Renderer2D::GetStats().DrawCalls==expectedBatches,"Texture slot overflow produced incorrect batch count");
    Check(ID()==int(100+limit),"Texture slot overflow lost final quad");
    std::cout<<"Selected fragment texture batch capacity: "<<limit<<'\n';
}
static void WorldTextChecks() {
    auto font=Hazel::Font::GetDefault(); Renderer2D::TextParams parameters;
    std::vector<Renderer2D::TextGlyph> ascii;Renderer2D::AppendTextGlyphs("Item",font,{},ascii);
    Check(ascii.size()==4 && std::all_of(ascii.begin(),ascii.end(),[&](const auto& glyph){return glyph.Page==ascii.front().Page;}),"Common ASCII glyphs fragmented across page draws");
    Begin(); Renderer2D::DrawString(u8"é",font,Transform(-.3f,-.3f,1),parameters,90); End();
    Check(Renderer2D::GetStats().QuadCount==1 && Pixels(90)>100,"UTF-8 glyph rendering/picking mismatch");
    Begin(); Renderer2D::DrawString("A \tA\nA\r",font,Transform(-.5f,.1f,.7f),{glm::vec4(1),.01f,.02f},91); End();
    Check(Renderer2D::GetStats().QuadCount==3 && Pixels(91)>50,"Text whitespace/spacing rendering mismatch");
    auto bold=CreateRef<Hazel::Font>("assets/fonts/opensans/OpenSans-Bold.ttf");
    Begin(); Renderer2D::DrawString("A",font,Transform(-.8f,-.3f,.8f),parameters,92);
    Renderer2D::DrawString("A",bold,Transform(.1f,-.3f,.8f),parameters,93); End();
    Check(Renderer2D::GetStats().DrawCalls==2 && Pixels(92)>50 && Pixels(93)>50,"Font atlas switch lost pending text");
    Begin(); Renderer2D::DrawString("",font,glm::mat4(1),parameters); End();
    Check(Renderer2D::GetStats().DrawCalls==0,"Empty text produced draw");
    Begin(); Renderer2D::DrawString("?",font,Transform(-.3f,-.3f,1),parameters,94); End();
    Check(Pixels(94)>0,"Question-mark glyph missing");
    Begin(); Renderer2D::DrawString(u8"🙂",font,Transform(-.3f,-.3f,1),parameters,94); End();
    Check(Renderer2D::GetStats().QuadCount==1 && Pixels(94)>0 && font->Layout(u8"🙂",-1,false)->MissingGlyphs==1,"Missing source glyph did not display explicit .notdef");
    bool rejected=false;
    try { Renderer2D::DrawString("A",{},glm::mat4(1),parameters); } catch(const std::invalid_argument&) { rejected=true; }
    Check(rejected,"Invalid text font accepted");
}
static void Overflow() {
    for (int kind=0;kind<4;++kind) {
        Begin(); const unsigned capacity=kind==2 ? 40000 : 20000;
        for(unsigned i=0;i<=capacity;++i) {
            const bool final=i==capacity; const auto transform=Transform(final?-.2f:10,final?-.2f:10);
            if(kind==0) Renderer2D::DrawQuad(transform,{1,0,0,1},110);
            if(kind==1) Renderer2D::DrawCircle(transform,{0,1,0,1},1,.005f,111);
            if(kind==2) Renderer2D::DrawLine({final?-.5f:10,0,0},{final?.5f:11,0,0},{0,0,1,1},112);
            if(kind==3) Renderer2D::DrawString("A",Hazel::Font::GetDefault(),transform,{},113);
        }
        End(); Check(Renderer2D::GetStats().DrawCalls==2 && Pixels(110+kind)>50,"Primitive capacity overflow lost final output");
        if(kind!=2) Check(Renderer2D::GetStats().QuadCount==capacity+1,"Overflow statistics lost geometry");
    }
}
static void GenericSubmit() {
    const std::string vertex=R"(#version 330 core
layout(location=0) in vec3 a_Position;
uniform mat4 u_ViewProjection; uniform mat4 u_Transform;
void main(){gl_Position=u_ViewProjection*u_Transform*vec4(a_Position,1);})";
    const std::string fragment=R"(#version 330 core
layout(location=0) out vec4 color; layout(location=1) out int entity;
void main(){color=vec4(1,0,1,1);entity=84;})";
    auto shader=Shader::Create("GenericSubmit",vertex,fragment); auto vao=VertexArray::Create();
    float vertices[]{-.5f,-.5f,0, .5f,-.5f,0, .5f,.5f,0, -.5f,.5f,0};
    auto buffer=VertexBuffer::Create(vertices,sizeof(vertices)); buffer->SetLayout({{ShaderDataType::Float3,"a_Position"}}); vao->AddVertexBuffer(buffer);
    unsigned indices[]{0,1,2,2,3,0}; vao->SetIndexBuffer(IndexBuffer::Create(indices,6));
    Begin(); Renderer2D::EndScene(); OrthographicCamera camera(-1,1,-1,1);
    Renderer::BeginScene(camera); Renderer::Submit(shader,vao,Transform(.5f,0,.5f)); Renderer::EndScene();
    Check(ID(96,64)==84 && ID()==-1 && Color(96,64)[2]>250,"Generic shader submit transform mismatch");
}
struct DriverMessages : LogReceiver {
    std::atomic<int> Count{0};
    void Receive(const LogRecord& record) override {
        if(record.Message.find("stage-f-driver-probe")!=std::string::npos)++Count;
    }
};
static void RenderingControls(Application& application, const RuntimeRendererRequests& requests) {
    const auto& caps=Renderer::GetCapabilities();const auto& resolved=Renderer::GetResolution();
    Check(application.GetWindow().IsVSync()==requests.VSync,"Prelaunch runtime interval request not submitted");
    auto* primary=static_cast<GLFWwindow*>(application.GetWindow().GetNativeWindow());
    glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);
    auto* other=glfwCreateWindow(16,16,"Interval ownership",nullptr,primary);
    Check(other!=nullptr,"Cannot create bounded shared-context fixture");
    glfwMakeContextCurrent(other);
    application.GetWindow().SetVSync(!requests.VSync);
    Check(glfwGetCurrentContext()==other,"Window interval changed caller's current context");
    application.GetWindow().SetVSync(requests.VSync);
    glfwMakeContextCurrent(primary);glfwDestroyWindow(other);
#ifdef HZ_PLATFORM_LINUX
    // Observation only: compositor overrides do not turn a submitted interval into measured timing.
    using DisplayProc=Display*(*)();using DrawableProc=unsigned long(*)();
    using ExtensionsProc=const char*(*)(Display*,int);using QueryProc=void(*)(Display*,unsigned long,int,unsigned*);
    const auto display=reinterpret_cast<DisplayProc>(glfwGetProcAddress("glXGetCurrentDisplay"));
    const auto drawable=reinterpret_cast<DrawableProc>(glfwGetProcAddress("glXGetCurrentDrawable"));
    const auto extensions=reinterpret_cast<ExtensionsProc>(glfwGetProcAddress("glXQueryExtensionsString"));
    const auto query=reinterpret_cast<QueryProc>(glfwGetProcAddress("glXQueryDrawable"));
    if(display && drawable && extensions && query) {
        const auto* list=extensions(display(),DefaultScreen(display()));
        if(list && std::string(list).find("GLX_EXT_swap_control")!=std::string::npos) {
            unsigned interval=0;query(display(),drawable(),0x20F1,&interval);
            std::cout<<"Submitted interval "<<requests.VSync<<", GLX driver-reported interval "<<interval<<"; frame timing unmeasured\n";
        }
    }
#endif
    const auto loaded=Renderer2D::GetQuadShaderLoadingPath();
    Check(loaded==(resolved.Effective.PreferShaderBinaries?Shader::ProgramLoadingPath::SPIRV:Shader::ProgramLoadingPath::GeneratedGLSL),
          "Renderer resolution differs from observable compiled 2D program");
    auto receiver=std::make_shared<DriverMessages>();auto subscription=Log::Observe(receiver);
    if(caps.DebugOutput) {
        Check(bool(glIsEnabled(GL_DEBUG_OUTPUT))==resolved.Effective.EnableDebugOutput,"Resolved debug policy not consumed by backend");
        glDebugMessageInsert(GL_DEBUG_SOURCE_APPLICATION,GL_DEBUG_TYPE_ERROR,901,GL_DEBUG_SEVERITY_MEDIUM,-1,"stage-f-driver-probe");
        Check(receiver->Count==int(resolved.Effective.EnableDebugOutput),"Driver callback capture differs from effective request");
    } else Check(!resolved.Effective.EnableDebugOutput && (!resolved.Requested.EnableDebugOutput || !resolved.DebugReason.empty()),"Unavailable driver debug path was advertised enabled");
    auto invalid=resolved.Requested;invalid.TextureSlots=1;bool rejected=false;
    try{RenderCommand::Init(invalid);}catch(const std::exception&){rejected=true;}
    Check(rejected && Renderer::GetSettings().TextureSlots==resolved.Effective.TextureSlots &&
          Renderer::GetResolution().Requested.TextureSlots==requests.TextureSlots && Renderer2D::GetQuadShaderLoadingPath()==loaded,
          "Failed policy validation changed live renderer/program state");
}
int main(int argc,char** argv) {
    if(argc==3&&std::string(argv[1])=="--multiscattering-reference") {
        try { MultiscatteringChecks(argv[2]); return 0; }
        catch(const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
    }
    try {
        if(argc==2&&std::string(argv[1])=="--ibl-reference-self-check") {
            SurfaceReferenceChecks();
            std::cout<<"PASS: independent FP64 reference self-checks; graphics regressions not executed\n";
            return 0;
        }
        if(argc>1&&(std::string(argv[1])=="--ibl-reference"||std::string(argv[1])=="--ibl-reference-ndf"||std::string(argv[1])=="--ibl-reference-sparse"))return IBLSurfaceReferenceCLI(argc,argv);
        Log::Init(); Fixture fixture; const auto cwd=std::filesystem::current_path();
        ApplicationSpecification invalid; invalid.Name="Migration Missing Shader"; invalid.Resources.Root=fixture.Directory/"missing-resources";
        bool rejected=false; try { Application failed(invalid); } catch(const std::exception&) { rejected=true; }
        Check(rejected && std::filesystem::current_path()==cwd,"Failed renderer startup did not recover working directory");
        const bool defaultOnly = argc == 2 && std::string_view(argv[1]) == "--default-settings";
        const bool reducedOnly = argc == 2 && std::string_view(argv[1]) == "--reduced-settings";
        if (defaultOnly || reducedOnly)
        {
            argc = 1; // Run the full ordinary fixture sequence for the requested settings.
            std::cout << std::unitbuf;
        }
        const bool pointShadows = argc == 3 && std::string(argv[1]) == "--point-shadows";
            const bool reflectionProbes = argc == 3 && std::string(argv[1]) == "--reflection-probes";
        const bool spotShadows = argc == 3 && std::string(argv[1]) == "--spot-shadows";
        for (bool reduced : {false, true}) {
            if ((defaultOnly && reduced) || (reducedOnly && !reduced))
                continue;
            std::cout << "Renderer2D settings: " << (reduced ? "two-slot GLSL" : "default")
                      << std::endl;
            ApplicationSpecification specification; specification.Name="Migration Renderer2D";
            RuntimeRendererRequests requests;
            if(reflectionProbes || pointShadows || spotShadows || ((argc==3 || argc==4) && (std::string(argv[1])=="--metal-parity" || std::string(argv[1])=="--renderer3d-parity" || (std::string(argv[1])=="--ggx-ms" || (std::string(argv[1])=="--local-lights" || std::string(argv[1])=="--shadows")))))requests.TextureSlots=4;
            if(reduced){requests.TextureSlots=2;requests.ShaderLoading=ShaderLoadingRequest::GLSLCompatibility;requests.VSync=false;}
            specification.Rendering=RendererPolicy::Settings(requests,reduced?DebugOutputRequest::Disabled:DebugOutputRequest::Enabled);
            specification.WindowVSync=requests.VSync;
            Application application(specification);
            struct TargetCleanup { ~TargetCleanup() { target.reset(); } } targetCleanup;
            glfwHideWindow(static_cast<GLFWwindow*>(application.GetWindow().GetNativeWindow()));
            std::cout<<"Renderer: "<<glGetString(GL_RENDERER)<<"; Version: "<<glGetString(GL_VERSION)<<'\n';
            if (argc == 3 && std::string(argv[1]) == "--cooked-texture") {
                CookedTextureChecks::Run(std::filesystem::absolute(std::filesystem::u8path(argv[2])),
                    [&](const Ref<Texture2D>& texture) {
                    const char* vertex = R"(#version 410 core
                        void main() {
                            vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
                            gl_Position = vec4(2.0*p - 1.0, 0, 1);
                        })";
                    const char* fragment = R"(#version 410 core
                        uniform sampler2D image;
                        out vec4 pixel;
                        void main() { pixel = textureLod(image, vec2(.5), floor(gl_FragCoord.x)); })";
                    GLuint program = glCreateProgram();
                    for (const auto& [type, text] : {std::make_pair(GL_VERTEX_SHADER, vertex),
                                                     std::make_pair(GL_FRAGMENT_SHADER, fragment)}) {
                        GLuint shader = glCreateShader(type);
                        glShaderSource(shader, 1, &text, nullptr);
                        glCompileShader(shader);
                        GLint status = GL_FALSE;
                        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
                        Check(status == GL_TRUE, "Cannot compile OpenGL cooked texture probe");
                        glAttachShader(program, shader);
                        glDeleteShader(shader);
                    }
                    glLinkProgram(program);
                    GLint linked = GL_FALSE;
                    glGetProgramiv(program, GL_LINK_STATUS, &linked);
                    Check(linked == GL_TRUE, "Cannot link OpenGL cooked texture probe");
                    GLuint vao = 0;
                    glGenVertexArrays(1, &vao);
                    FramebufferSpecification pixels;
                    pixels.Width = 5; pixels.Height = 1;
                    pixels.Attachments = {FramebufferTextureFormat::RGBA32F};
                    auto framebuffer = Framebuffer::Create(pixels);
                    framebuffer->Bind();
                    glDisable(GL_DEPTH_TEST);
                    glDisable(GL_BLEND);
                    glUseProgram(program);
                    glBindVertexArray(vao);
                    texture->Bind(0);
                    GLint compressed = GL_FALSE;
                    glGetTexLevelParameteriv(GL_TEXTURE_2D, 4, GL_TEXTURE_COMPRESSED, &compressed);
                    Check(bool(compressed) == (texture->GetCookedStorage()->Format == CookedTextureFormat::BC7),
                          "Unexpected native OpenGL compressed storage");
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                    std::array<std::array<float,4>,5> result{};
                    glReadPixels(0, 0, 5, 1, GL_RGBA, GL_FLOAT, result.data());
                    glUseProgram(0);
                    glBindVertexArray(0);
                    glDeleteProgram(program);
                    glDeleteVertexArrays(1, &vao);
                    Check(glGetError() == GL_NO_ERROR, "OpenGL cooked sampling failed");
                    return result;
                });
                return 0;
            }
            FramebufferSpecification framebuffer; framebuffer.Width=128; framebuffer.Height=128;
            framebuffer.Attachments={FramebufferTextureFormat::RGBA8,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
            target=Framebuffer::Create(framebuffer);
            Check(Renderer::GetSettings().TextureSlots==(requests.TextureSlots == 4 ? 4u : reduced ? 2u : std::min(32u,Renderer::GetCapabilities().MaxTextureSlots)),"Application renderer settings mismatch");
            if(reflectionProbes || pointShadows || spotShadows || (argc==3 && (std::string(argv[1])=="--ggx-ms" || (std::string(argv[1])=="--local-lights" || std::string(argv[1])=="--shadows")))) {
                (reflectionProbes?ReflectionProbeQualification:pointShadows?PointShadowQualification:spotShadows?SpotShadowQualification:std::string(argv[1])=="--shadows"?DirectionalShadowQualification:std::string(argv[1])=="--local-lights"?LocalLightingQualification:MultiscatteringQualification)(std::filesystem::absolute(argv[2]), [](const Ref<Framebuffer>& framebuffer) {
                    const auto& spec = framebuffer->GetSpecification();
                    auto result = CreateRef<FramebufferReadback>(); result->Width=spec.Width; result->Height=spec.Height;
                    result->Color.resize(size_t(spec.Width)*spec.Height);result->Entity.resize(result->Color.size());result->Depth.resize(result->Color.size());
                    glReadBuffer(GL_COLOR_ATTACHMENT0);glReadPixels(0,0,spec.Width,spec.Height,GL_RGBA,GL_FLOAT,result->Color.data());
                    glReadBuffer(GL_COLOR_ATTACHMENT1);glReadPixels(0,0,spec.Width,spec.Height,GL_RED_INTEGER,GL_INT,result->Entity.data());
                    glReadPixels(0,0,spec.Width,spec.Height,GL_DEPTH_COMPONENT,GL_FLOAT,result->Depth.data());
                    Check(glGetError()==GL_NO_ERROR,"3D parity GL readback failed");
                    framebuffer->Unbind(); result->Completed=true; return result;
                });
                return 0;
            }
            if(argc==3 && std::string(argv[1])=="--renderer3d-parity") {
                Renderer3DParity(std::filesystem::absolute(argv[2]), [](const Ref<Framebuffer>& framebuffer) {
                    const auto& spec = framebuffer->GetSpecification();
                    auto result = CreateRef<FramebufferReadback>(); result->Width=spec.Width; result->Height=spec.Height;
                    result->Color.resize(size_t(spec.Width)*spec.Height);result->Entity.resize(result->Color.size());result->Depth.resize(result->Color.size());
                    glReadBuffer(GL_COLOR_ATTACHMENT0);glReadPixels(0,0,spec.Width,spec.Height,GL_RGBA,GL_FLOAT,result->Color.data());
                    glReadBuffer(GL_COLOR_ATTACHMENT1);glReadPixels(0,0,spec.Width,spec.Height,GL_RED_INTEGER,GL_INT,result->Entity.data());
                    glReadPixels(0,0,spec.Width,spec.Height,GL_DEPTH_COMPONENT,GL_FLOAT,result->Depth.data());
                    Check(glGetError()==GL_NO_ERROR,"3D parity GL readback failed");
                    framebuffer->Unbind(); result->Completed=true; return result;
                });
                return 0;
            }
            if((argc==3 || argc==4) && std::string(argv[1])=="--metal-parity") {
                const auto runtimeFrames=argc==4?std::stoul(argv[3]):80UL;
                Check(runtimeFrames>=80 && runtimeFrames<=6000,"Runtime frame count must be 80..6000");
                const auto output=std::filesystem::absolute(argv[2]);std::filesystem::create_directories(output);
                FramebufferSpecification spec;spec.Width=spec.Height=128;
                spec.Attachments={FramebufferTextureFormat::RGBA32F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
                auto parity=Framebuffer::Create(spec);
                for(unsigned phase=0;phase<4;++phase) {
                    parity->Bind();RenderCommand::SetClearColor(glm::vec4(0));RenderCommand::Clear();parity->ClearAttachment(1,-1);
                    DrawRenderer2DParity(phase);
                    std::vector<glm::vec4> colors(128*128);std::vector<int32_t> ids(colors.size());std::vector<float> depths(colors.size());
                    glReadBuffer(GL_COLOR_ATTACHMENT0);glReadPixels(0,0,128,128,GL_RGBA,GL_FLOAT,colors.data());
                    glReadBuffer(GL_COLOR_ATTACHMENT1);glReadPixels(0,0,128,128,GL_RED_INTEGER,GL_INT,ids.data());
                    glReadPixels(0,0,128,128,GL_DEPTH_COMPONENT,GL_FLOAT,depths.data());
                    Check(glGetError()==GL_NO_ERROR,"Native GL parity readback failed");
                    std::ofstream file(output/("mixed-opengl-"+std::to_string(phase)+".bin"),std::ios::binary);
                    for(size_t i=0;i<colors.size();++i) {
                        file.write(reinterpret_cast<const char*>(&colors[i]),16);
                        file.write(reinterpret_cast<const char*>(&ids[i]),4);
                        file.write(reinterpret_cast<const char*>(&depths[i]),4);
                    }
                    Check(bool(file),"Cannot save native GL parity fixture");parity->Unbind();
                }
                auto project=Project::LoadCandidate(std::filesystem::absolute("tests/fixtures/Renderer2D/Renderer2D.hproj"));
                project->GetConfig().Rendering=requests; // private candidate matches this reduced-slot host
                RuntimeSession session;session.Start(project,project->LoadScene(project->GetConfig().StartScene));
                SceneRenderView runtimeView;
                spec.Attachments={FramebufferTextureFormat::RGBA16F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
                for(const auto extent : {glm::uvec2(1280,720),glm::uvec2(1920,1080)}) {
                    spec.Width=extent.x;spec.Height=extent.y;
                    auto display=Framebuffer::Create(spec);
                    session.Resize(extent.x,extent.y);session.ResizeFramebuffer(extent.x,extent.y);
                    session.SetRenderTarget(display);session.SetInput({-1,-1},false);
                    for(unsigned frame=0;frame<runtimeFrames;++frame) {
                        display->Bind();RenderCommand::SetClearColor(session.GetScene()->Presentation().Background);
                        RenderCommand::Clear();display->ClearAttachment(1,-1);
                        session.RouteUIInput(GameUI::DeviceSample{},1.f/60,false);
                        session.GetScene()->OnUpdateRuntime(Timestep(1.f/60),&runtimeView,display);
                    }
                    const auto save=[&](const std::string& name) {
                    std::vector<glm::vec4> colors(size_t(extent.x)*extent.y);std::vector<int32_t> ids(colors.size());std::vector<float> depths(colors.size());
                    glReadBuffer(GL_COLOR_ATTACHMENT0);glReadPixels(0,0,extent.x,extent.y,GL_RGBA,GL_FLOAT,colors.data());
                    glReadBuffer(GL_COLOR_ATTACHMENT1);glReadPixels(0,0,extent.x,extent.y,GL_RED_INTEGER,GL_INT,ids.data());
                    glReadPixels(0,0,extent.x,extent.y,GL_DEPTH_COMPONENT,GL_FLOAT,depths.data());
                    Check(glGetError()==GL_NO_ERROR,"Native GL runtime readback failed");
                    std::ofstream file(output/(name+std::to_string(extent.x)+"x"+std::to_string(extent.y)+".bin"),std::ios::binary);
                    for(size_t i=0;i<colors.size();++i) {
                        file.write(reinterpret_cast<const char*>(&colors[i]),16);file.write(reinterpret_cast<const char*>(&ids[i]),4);file.write(reinterpret_cast<const char*>(&depths[i]),4);
                    }
                    Check(bool(file),"Cannot save GL runtime fixture");
                    };
                    save("runtime-");
                    FocusRenderer2DRuntimeUI(session);
                    display->Bind();RenderCommand::SetClearColor(session.GetScene()->Presentation().Background);RenderCommand::Clear();display->ClearAttachment(1,-1);
                    session.GetScene()->OnUpdateRuntime(Timestep(0),&runtimeView,display);save("runtime-focus-");
                    display->Unbind();session.CancelUIGestures();session.SetInput({-1,-1},false);session.SetRenderTarget({});
                }
                session.Stop();
                LineCoverageProbe(output/"lines");
                std::cout<<"PASS native OpenGL shared M3 and authored world/UI fixtures\n";return 0;
            }
            if(argc==3 && std::string(argv[1])=="--line-coverage-probe"){LineCoverageProbe(std::filesystem::absolute(argv[2]));return 0;}
            RenderingControls(application,requests);
            if(argc==2 && std::string(argv[1])=="--ibl-horizon"){
                IBLRenderingChecks();
                std::cout<<"PASS unchanged IBL horizon regressions\n";
                return 0;
            }
            if(argc>1 && std::string(argv[1])=="--ibl-integration-probe")return IBLIntegrationProbe(argc,argv);
            if((argc==2 && std::string(argv[1])=="--geometric-edges") || !FileSystem::GetEnvironmentPath("HAZEL_UNLIT_INTERPOLATION_PROBE").empty()){GeometricNormalChecks();std::cout<<"NOT EXECUTED: other graphics regressions (focused geometric-edge mode)\n";return 0;}
            if(argc==2 && std::string(argv[1])=="--profile-overflow"){TextOverflowProfile();return 0;}
            if(argc==2 && std::string(argv[1])=="--profile-typography"){TypographyRenderProfile();return 0;}
            std::cout << "Renderer2D text compositing" << std::endl;
            TextCompositingChecks(argc>1 && std::string(argv[1])=="--reproduce-d8");
            if(argc>1)return 0;
            std::cout << "Renderer2D direct PBR and selection outline" << std::endl;
            DirectPBRChecks();SelectionOutlineChecks();
            std::cout << "Renderer2D IBL and surface controls" << std::endl;
            IBLRenderingChecks();
            GeometricNormalChecks();
            CanonicalColorChecks();
            std::cout << "Renderer2D primitives, textures, typography and batching" << std::endl;
            Primitives();
            Textures();
            WorldTextChecks();
            GlyphPageChecks();
            TextOverflowRenderChecks();
            TextEmphasisRenderChecks();
            PagePressurePixels();
            Overflow();
            GenericSubmit();
            OrderedBatchChecks();
            Check(glGetError()==GL_NO_ERROR,"Final renderer GL error");
            target->Unbind(); target.reset(); glEnable(GL_DEPTH_TEST);
        }
        PrintLoadedNativeImages();
        const char *coverage = defaultOnly ? "default settings" : reducedOnly ? "two-slot/GLSL settings" : "default and two-slot/GLSL settings";
        std::cout<<"PASS: "<<coverage<<", actual quad/circle/line/text shaders, color/entity picking, rotation/tiling/tint/sprites, UTF-8/atlas switch, all primitive capacity flushes, generic submit and failed-constructor recovery\n";
        return 0;
    } catch(const std::exception& e) { std::cerr<<"FAIL: "<<e.what()<<'\n'; target.reset(); return 1; }
}
