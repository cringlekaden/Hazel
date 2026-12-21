#include "Hazel/Core/OperationProgress.h"
// Run the actual WAV decoder, voice graph and managed binding without an OS device.
namespace Hazel {
struct RuntimeAudioChecks {
    static void WriteClip(const std::filesystem::path& path) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary);
        auto word = [&](unsigned value) { out.put(char(value & 255)); out.put(char(value >> 8)); };
        auto dword = [&](unsigned value) { word(value & 65535); word(value >> 16); };
        // Stereo PCM16, 256 frames with opposite signs on the two channels.
        out << "RIFF"; dword(36 + 1024); out << "WAVEfmt "; dword(16);
        word(1); word(2); dword(48000); dword(192000); word(4); word(16);
        out << "data"; dword(1024);
        for (int i = 0; i < 256; ++i) { word(16384); word(49152); }
        Check(out.good(), "Could not write audio fixture");
    }

    static void Expect(AudioPlayback& audio, float amplitude) {
        float pcm[256]{};
        audio.ReadOffline(pcm, 128);
        Check(std::abs(pcm[254] - amplitude) < .0001f && std::abs(pcm[255] + amplitude) < .0001f,
              "Unexpected stereo mix, gain or retired voice");
    }

    static void Run(const Ref<Project>& project) {
        RuntimeSession session;
        session.Resize(400, 300);
        auto source = Make("Cue", "Migration.InitialAudioProbe");
        source->SetAssets(project->GetAssets());
        const auto caller = std::this_thread::get_id();
        int refreshes = 0;
        auto refresh = [&] {
            Check(caller == std::this_thread::get_id(), "Play refresh left the scene thread");
            ++refreshes;
        };
        Check(!RuntimeSession::PrepareAudio({}, refresh) && refreshes == 1, "Silent refresh skipped");
        {
            OperationProgress::Scope observer([](const auto&, size_t, size_t) {});
            Check(!RuntimeSession::PrepareAudio(source, refresh) && refreshes == 2,
                  "Script-only refresh skipped or opened a device without WAV");
            bool failed = false;
            try {
                RuntimeSession::PrepareAudio(source, [] { throw std::runtime_error("refresh failed"); });
            } catch (const std::runtime_error& e) { failed = std::string(e.what()) == "refresh failed"; }
            Check(failed && !session.GetScene(), "Failed Play refresh was not propagated");
        }
        auto& clip = source->GetEntityByUUID(2).AddComponent<AudioSourceComponent>();
        clip.Clip = "Audio/control.wav";
        clip.Loop = true;
        clip.Gain = .5f;
        const auto path = project->GetAssetRoot() / clip.Clip;
        WriteClip(path);
        AudioPlayback::ValidateClip(path);
        auto next = Make("Quiet");
        SceneSerializer(next, project->GetAssetRoot()).Serialize(
            (project->GetAssetRoot() / "Scenes/Quiet.hazel").generic_u8string());

        Scope<AudioPlayback> prepared(new AudioPlayback(true));
        auto* sink = prepared.get();
        session.Start(project, source, std::move(prepared));
        auto scene = session.GetScene();
        Check(scene->m_Audio.get() == sink && ScriptEngine::GetEntityScriptInstance(2)->GetFieldValue<int>("Starts") == 1,
              "OnCreate did not use the prepared engine exactly once");
        Expect(*sink, .25f);
        session.SetAudioVolume(.5f);
        scene->SetPaused(true);
        RunRuntimeTick(session, 0);
        Expect(*sink, .125f);
        Expect(*sink, .125f); // Past EOF, still looping while paused.
        scene->SetPaused(false);
        auto owner = scene->GetEntityByUUID(2);
        Check(scene->PlayAudio(owner) && scene->m_Audio.get() == sink, "Gameplay rebuilt the device");
        Expect(*sink, .125f);
        Check(session.RequestSceneLoad("Scenes/Quiet.hazel"), "Audio transition rejected");
        RunRuntimeTick(session, 0);
        Check(!scene->m_Audio && session.GetScene()->m_Audio.get() == sink, "Transition lost device ownership");
        Expect(*sink, 0);
        for (uint64_t i = 1; i <= 32; ++i)
            Check(sink->Play(i, path, .01f, true), "Voice budget exhausted early");
        Check(!sink->Play(33, path, .01f, true) && sink->Play(1, path, .01f, true), "Voice limit or owner restart failed");
        sink->Stop(1);
        Check(sink->Play(33, path, .01f, true), "Stopped voice retained capacity");
        session.Stop();

        // A failed start must not publish a live session or poison the next Play.
        auto automatic = Make("Automatic");
        automatic->SetAssets(project->GetAssets());
        auto& cue = automatic->GetEntityByUUID(2).AddComponent<AudioSourceComponent>();
        cue = clip;
        cue.PlayOnStart = true;
        std::ofstream(path, std::ios::binary) << "invalid";
        bool rejected = false;
        try { session.Start(project, automatic, Scope<AudioPlayback>(new AudioPlayback(true))); }
        catch (const std::runtime_error&) { rejected = true; }
        Check(rejected && !session.GetScene() && !ScriptEngine::GetRuntimeSession(), "Invalid WAV left a live session");
        WriteClip(path);
        for (int i = 0; i < 8; ++i) {
            session.Start(project, automatic, Scope<AudioPlayback>(new AudioPlayback(true)));
            auto retained = session.GetScene();
            Check(bool(retained->m_Audio), "Play on Start lost its sink");
            Expect(*retained->m_Audio, .25f);
            session.Stop();
            Check(!retained->m_Audio, "Stopped scene retained voices");
        }
        std::cout << "PASS: prepared audio, managed OnCreate, stereo mix, volume, loop, pause, owner restart, "
                     "32/33 voices, transition, bad WAV and repeated Play on Start\n";
    }
};
}
