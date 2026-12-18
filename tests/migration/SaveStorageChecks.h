#pragma once
#include "SaveProbe.h"
#include "Hazel/Project/SaveNames.h"
#include <chrono>
#include "Hazel/Core/FileLease.h"
#include <cstdlib>
#include <vector>

#ifdef HZ_SAVE_TEST_HOOKS
namespace Hazel {
static std::function<void(const std::filesystem::path&,bool)> s_SaveProbe;
void SavePublicationProbe(const std::filesystem::path& path, bool published) {
    if (s_SaveProbe) s_SaveProbe(path, published);
}
}
#endif

namespace SaveStorage {
using namespace SaveProbe;
using Hazel::FileSystem;
using Hazel::WriteMode;
using Probe = Hazel::RuntimeStorageProbe;

inline fs::path Slot(const fs::path& root) { return root / "Keeper/slot-normal.save"; }
inline void Seed(const fs::path& path, const std::string& text) {
    FileSystem::WriteFileAtomically(path, [&](auto& out) { out << text; });
}

inline std::string Invalid(const std::string& kind) {
    const std::string prefix = "Version: 1\nOwner: Keeper\nSlot: normal\n";
    if (kind == "future") return "Version: 99\nOwner: Keeper\nSlot: normal\nPayload: new\n";
    if (kind == "malformed") return "[malformed";
    if (kind == "owner") return "Version: 1\nOwner: Other\nSlot: normal\nPayload: foreign\n";
    if (kind == "slot") return "Version: 1\nOwner: Keeper\nSlot: other\nPayload: foreign\n";
    if (kind == "missing") return prefix;
    if (kind == "unknown") return prefix + "Payload: opaque\nUnknown: 1\n";
    if (kind == "duplicate") return prefix + "Payload: one\nPayload: two\n";
    if (kind == "empty") return prefix + "Payload: \"\"\n";
    if (kind == "nul") return prefix + "Payload: \"a\\0b\"\n";
    if (kind == "encoding") return prefix + "Payload: " + char(0xff) + "\n";
    if (kind == "oversized") return prefix + "Payload: " + std::string(RuntimeStorage::MaximumPayload + 1, 't');
    if (kind == "huge") return std::string(RuntimeStorage::MaximumPayload * 8 + 4097, 'x');
    throw std::invalid_argument("Unknown envelope " + kind);
}

inline void InvalidCase(const fs::path& root, const std::string& name, bool reopen) {
    const auto split = name.find('-');
    const auto mode = name.substr(0, split), seed = Invalid(name.substr(split + 1));
    auto checkDisk = [&] {
        const auto cold = Cold(root, "Keeper", "normal");
        return !cold.Accepted && Hazel::FileDocument::Read(Slot(root)) == seed;
    };
    if (reopen) { Require(checkDisk(), "Restart lost the rejected incumbent"); return; }
    RuntimeStorage client;
    client.Configure(root, "Keeper", true);
    if (mode == "cached") client.Write("normal", "accepted");
    fs::create_directories(root / "Keeper");
    Seed(Slot(root), seed);
    const auto before = Snapshot(root, "before");
    if (mode == "read") Require(!Read("incumbent", client, "normal").Accepted, "Invalid fixture admitted");
    if (mode == "cached") {
        Require(Probe::Accepted(client, "normal") == "accepted", "Fixture lost accepted overlay");
        Require(!Cold(root, "Keeper", "normal").Accepted, "Fixture should reject cold");
    }
    const bool saved = Write(client, "normal", "old-client");
    const auto visible = Probe::Accepted(client, "normal");
    const bool intact = checkDisk();
    const auto after = Snapshot(root, "after");
    Require(!saved && before == after && intact &&
            (mode == "cached" ? visible == "accepted" : visible.empty() && !Read("session", client, "normal").Accepted),
            "Unreadable or foreign progress was replaced, exposed or cached");
}

inline void Spelling(const fs::path& root, const std::string& name, bool reopen) {
    const bool slot = name == "case-slot";
    const std::string key = slot ? "Best" : "normal", alias = slot ? "best" :
        (name == "case-sibling" ? "different" : "normal"), other = slot ? "Keeper" : "keeper";
    auto verify = [&] {
        const auto a = Cold(root, "Keeper", key);
        const auto b = Cold(root, other, alias);
        return a.Is("first") && (!b.Accepted || b.Value.empty());
    };
    if (reopen) { Require(verify(), "Restart lost first spelling or admitted alias"); return; }
    RuntimeStorage first, second;
    first.Configure(root, "Keeper", true);
    first.Write(key, "first");
    if (!slot) {
        const auto locked = Snapshot(root, "locked");
        Require(!Attempt("contender", [&] { second.Configure(root / ".", other, true); }) &&
                Snapshot(root, "busy") == locked, "Contender changed disk");
        first.Clear();
        second.Configure(root, other, true);
    }
    auto& writer = slot ? first : second;
    std::cout << "owner-alias-exists=" << fs::exists(root / "keeper")
              << " slot-alias-exists=" << fs::exists(root / "Keeper" / ("slot-" + alias + ".save")) << '\n';
    const auto before = Snapshot(root, "before");
    const bool accepted = Write(writer, alias, "second");
    const auto a = Cold(root, "Keeper", key);
    const auto b = Read("writer-session", writer, alias);
    const bool cold = verify();
    const auto after = Snapshot(root, "after");
    Require(!accepted && a.Is("first") && (!b.Accepted || b.Value.empty()) && cold && before == after,
            "Alternate spelling must not claim a game directory or slot");
}

inline void Competition(const fs::path& root, const std::string& name, bool reopen) {
    const bool removed = name == "deleted";
    const std::string expected = removed ? "" : "winner";
    if (reopen) { Require(Cold(root, "Keeper", "normal").Is(expected), "Restart lost winner"); return; }
    RuntimeStorage a, b;
    a.Configure(root, "Keeper", true);
    Require(!Attempt("contender", [&]{ b.Configure(root, "Keeper", true); }), "Second writer admitted");
    if (name != "stale-absent") a.Write("normal", "accepted");
    if (name == "stale-read") a.Configure(root, "Keeper", true);
    Require(Read("observed", a, "normal").Is(name == "stale-absent" ? "" : "accepted"), "Bad initial read");
    if (removed) fs::remove(Slot(root));
    else if (name == "peer") {
        // A second invocation must be refused while this process has a warm overlay.
        FileSystem::WriteNewFile(root / ".waiting", "synthetic");
        std::cout << "waiting for peer" << std::endl;
        std::string answer;
        Require(bool(std::getline(std::cin, answer)) && answer == "published", "Peer did not finish");
        Require(Cold(root, "Keeper", "normal").Is("accepted"), "Rejected peer changed incumbent");
        a.Write("after-peer", "still active");
        Require(Cold(root, "Keeper", "after-peer").Is("still active"), "Busy peer disabled first writer");
    }
    if (!removed) {
        // Noncooperating replacement, independent of the refused second player.
        fs::create_directories(Slot(root).parent_path());
        Seed(Slot(root), "Version: 1\nOwner: Keeper\nSlot: normal\nPayload: winner\n");
    }
    const auto before = Snapshot(root, "before");
    const bool saved = Write(a, "normal", "stale");
    const auto visible = Probe::Accepted(a, "normal");
    const auto fresh = Cold(root, "Keeper", "normal");
    const auto after = Snapshot(root, "after");
    Require(!saved && before == after && fresh.Is(expected) &&
            ((name != "deleted" && name != "stale-cached" && name != "peer") || visible == "accepted"),
            "Stale client overwrote the current disk state or published false success");
    Require(!Write(a, "normal", "stale") && Read("refresh", a, "normal").Is(expected),
            "Retry bypassed conflict or refresh hid disk");
    a.Clear();
    b.Configure(root, "Keeper", true);
    Require(b.Read("normal") == expected, "Reacquisition replayed a stale view");
}

inline void PathHazard(const fs::path& root, const std::string& name) {
    const auto file = Slot(root), dir = file.parent_path();
    RuntimeStorage client;
    client.Configure(root, "Keeper", true);
    client.Write("normal", "accepted");
    if (name == "directory") { fs::rename(file, root / "prior"); fs::create_directory(file); }
    if (name == "file-link" || name == "dangling") {
        fs::rename(file, root / "prior");
        fs::create_symlink(name == "dangling" ? "../absent" : "../prior", file);
    }
    if (name == "hard-link") fs::create_hard_link(file, root / "prior");
    if (name == "owner-link") { fs::rename(dir, root / "target"); fs::create_directory_symlink("target", dir); }
    const auto before = Snapshot(root, "before");
    const bool denied = name == "read-denied" || name == "write-denied";
    const auto restrict = name == "read-denied" ? file : dir;
    const auto old = fs::status(restrict).permissions();
    if (denied) fs::permissions(restrict, name == "read-denied" ? fs::perms::none : fs::perms::owner_read | fs::perms::owner_exec);
    const auto prior = Cold(root, "Keeper", "normal");
    const bool saved = Write(client, "normal", "unexpected");
    const auto visible = Probe::Accepted(client, "normal");
    if (denied && fs::exists(restrict)) fs::permissions(restrict, old);
    const auto after = Snapshot(root, "after");
    const auto cold = Cold(root, "Keeper", "normal");
    Require(name != "read-denied" || !prior.Accepted, "Read restriction not enforced on this platform");
    Require(!saved && before == after && visible == "accepted" && (!denied || cold.Is("accepted")) && (denied || !cold.Accepted),
            "Unexpected link, inaccessible incumbent or failed write changed publication");
}

inline void Atomic(const fs::path& root, const std::string& name) {
    const auto file = Slot(root);
    RuntimeStorage client;
    client.Configure(root, "Keeper", true);
    client.Write("normal", "accepted");
    const auto before = Snapshot(root, "before");
    bool entered = false;
    const bool saved = Attempt("atomic sibling", [&] {
        FileSystem::WriteFileAtomically(file, [&](auto& out) {
            out << "partial" << std::flush;
            entered = true;
            if (name == "interrupt") {
                std::cout << "interrupt before publication" << std::endl;
                std::_Exit(73);
            }
            if (name == "throw") throw std::runtime_error("injected writer failure");
            if (name == "stream") out.setstate(std::ios::badbit);
        }, name == "exclusive" ? WriteMode::CreateNew : WriteMode::Replace);
    });
    const auto visible = Probe::Accepted(client, "normal");
    const auto cold = Cold(root, "Keeper", "normal");
    const auto after = Snapshot(root, "after");
    Require(entered && !saved && before == after && visible == "accepted" && cold.Is("accepted"),
            "Atomic primitive damaged the incumbent");
}

inline void Limits(const fs::path& root) {
    RuntimeStorage client;
    client.Configure(root, "Keeper", true);
    client.Write("normal", "accepted");
    const auto before = Snapshot(root, "before");
    const std::vector<std::string> invalid = {"", ".", "..", "a/b", "C:drive", "a\\b", "has space", "x.",
        "a?", "CON.log", "pRn", "aux", "NUL", "com1", "LPT9.foo", u8"é", std::string("a\0b", 3), std::string(97, 'x')};
    for (const auto& key : invalid) {
        Require(!RuntimeStorage::ValidName(key), "Invalid portable name");
        Require(!Write(client, key, "bad") && !Read("invalid", client, key).Accepted, "Unsafe slot accepted");
        RuntimeStorage other;
        if (key.empty()) {
            other.Configure(root, "", true);
            Require(!Write(other, "normal", "bad") && !Read("blank", other, "normal").Accepted, "Blank namespace enabled");
        } else Require(!Attempt("configure", [&] { other.Configure(root, key, true); }), "Unsafe namespace accepted");
    }
    const std::vector<std::string> badPayloads = {"", std::string("a\0b", 3), "\xff", "\xed\xa0\x80",
        "\xed\xb0\x80", "\xc0\x80", std::string(65537, 'z')};
    for (const auto& value : badPayloads)
        Require(!Write(client, "normal", value) && Read("session", client, "normal").Is("accepted"), "Invalid UTF-8 replaced save");
    Require(before == Snapshot(root, "after") && Cold(root, "Keeper", "normal").Is("accepted"), "Refused input mutated disk");
    const std::string max(96, 'K');
    client.Configure(root, max, true);
    const std::string payload = std::string(65532, 'x') + u8"🚀";
    Require(Write(client, max, payload) && Cold(root, max, max).Is(payload), "Boundary rejected");
}

inline void RoundTrip(const fs::path& root, const std::string& name, bool reopen) {
    const std::string owner = name == "fresh-lower" ? "keeper" : "Keeper";
    const std::string key = name == "fresh-lower" ? "different" : "Best";
    const std::string final = u8"unrecognized game v99: Café Ελληνικά 🚀";
    if (!reopen) {
        RuntimeStorage client;
        client.Configure(root, owner, true);
        Require(Read("missing", client, key).Is(""), "Missing is not empty");
        Snapshot(root, "before");
        for (const char* data : {"null", "NULL", "yes", "\n\n", "\x01", "a\r\nb", u8"💡", "----", "end  ", "[opaque game data"}) {
            Require(Write(client, key, data) && Read("session", client, key).Is(data) &&
                    Cold(root, owner, key).Is(data), "Lost opaque payload");
        }
        Snapshot(root, "opaque");
        Require(Write(client, key, final) && Read("session", client, key).Is(final), "Exact replacement failed");
    }
    const auto disk = Snapshot(root, "after");
    Require(disk.count(owner + "/slot-" + key + ".save") && Cold(root, owner, key).Is(final),
            "Original spelling or game-defined payload did not round trip");
}

inline void Additional(const fs::path& root, const std::string& name, bool reopen) {
    const auto path = Slot(root);
    if (reopen) {
        Require(Cold(root, "Keeper", "normal").Is("accepted"), "Additional control restart");
        if (name == "identity") {
            Require(Cold(root, "Keeper", "engine-ui-bindings-2").Is("still available") &&
                    Cold(root, "Keeper", "engine-ui-bindings").Is(""), "Retired or unrelated slot changed");
        }
        if (name == "dense")
            Require(Cold(root, "Dense", "boundary").Is(std::string(65536,'A')) &&
                    Cold(root, "Keeper", "score").Is("1003"), "Dense save missing");
        return;
    }
    RuntimeStorage client;
    client.Configure(root, "Keeper", true);
    client.Write("normal", "accepted");
    if (name == "twins") {
        for (std::string key : {"Keeper", "slot-Best.save"}) {
            Hazel::SaveNames::Entries group;
            group.Add(key, key);
            group.Add(Hazel::SaveNames::Fold(key), key);
            group.Check(key, true, false);
            Require(!Attempt("simulated twins", [&]{ group.Check(key, true, true); }), "Allowed twin write");
        }
        client.Write("Best", "first");
        if (!fs::exists(root / "keeper")) {
            fs::create_directory(root / "keeper");
            Seed(root / "keeper/slot-normal.save", "Version: 1\nOwner: keeper\nSlot: normal\nPayload: lower");
            Seed(root / "Keeper/slot-best.save", "Version: 1\nOwner: Keeper\nSlot: best\nPayload: second");
            const auto before = Snapshot(root, "twins");
            Require(Cold(root, "keeper", "normal").Is("lower") && client.Read("Best") == "first" &&
                    client.Read("best") == "second" && !Write(client, "other", "unsafe") &&
                    !Write(client, "Best", "unsafe") && Snapshot(root, "after") == before, "Native twin histories");
            std::cout << "Native case-sensitive twin control" << std::endl;
        } else std::cout << "Native case-sensitive control NOT RUN" << std::endl;
    } else if (name == "mixed") {
        Seed(path.parent_path() / "slot-other.save", "Version: 1\nOwner: keeper\nSlot: other\nPayload: lower");
        auto before = Snapshot(root, "mixed");
        Require(!Write(client, "new", "unsafe") && !Write(client, "normal", "unsafe") &&
                client.Read("normal") == "accepted" && Snapshot(root, "after") == before, "Mixed owner overwrite");
    } else if (name == "identity") {
        const auto bytes = Hazel::FileDocument::Read(path);
        Seed(path, bytes);
        Require(!Write(client, "normal", "replacement") && client.Read("normal") == "accepted", "Missed identity change");
        Seed(path, "[broken");
        Require(!Read("broken",client,"normal").Accepted, "Invalid read succeeded");
        Seed(path, bytes);
        Require(!Write(client,"normal","blind") && client.Read("normal") == "accepted", "Failed read granted write");
        client.Write("normal","accepted");
        const auto unchanged = Snapshot(root, "before retired writes");
        for (auto key : {"engine-ui-bindings", "Engine-UI-Bindings", "ENGINE-UI-BINDINGS"})
            Require(!Write(client, key, "legacy") && client.Read(key).empty(), "Absent retired slot writable");
        Require(Snapshot(root, "after retired writes") == unchanged, "Retired write touched disk");
        client.Write("engine-ui-bindings-2", "still available");
        client.Clear();
        RuntimeStorage other;
        other.Configure(root, "Keeper", true);
        other.Write("normal", "fresh");
        other.Clear();
        client.Configure(root, "Keeper", true);
        Require(client.Read("normal") == "fresh", "Reacquired writer kept stale state");
        client.Write("normal", "accepted");
    } else if (name == "lock-link") {
        client.Clear();
        auto lock = root / "@hazel-writers/keeper.lock";
        fs::rename(lock,root/"saved-lock");
        fs::create_symlink("../saved-lock",lock);
        auto before = Snapshot(root, "linked");
        Require(!Attempt("unsafe lease", [&]{ client.Configure(root,"Keeper",true); }) &&
                Snapshot(root,"retained") == before, "Followed a linked lease");
    } else if (name == "dense") {
        for (int i=0; i<4; ++i) {
            const auto start = std::chrono::steady_clock::now();
            client.Write("score", std::to_string(1000+i));
            const auto elapsed = std::chrono::steady_clock::now()-start;
            std::cout << "score one sibling, four bytes us=" <<
                std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count() << std::endl;
        }
        Require(client.Read("score") == "1003", "Score save failed");
        client.Configure(root, "Dense", true);
        const auto dense = root / "Dense";
        fs::create_directory(dense);
        for (int i=0; i<256; ++i) {
            const auto key = "entry" + std::to_string(i);
            Seed(dense/("slot-"+key+".save"),"Version: 1\nOwner: Dense\nSlot: "+key+"\nPayload: value");
        }
        for (int i=0; i<4; ++i) {
            const auto start = std::chrono::steady_clock::now();
            client.Write("boundary",std::string(65536,'A'));
            const auto elapsed = std::chrono::steady_clock::now()-start;
            std::cout << "dense 256 siblings, max payload us=" <<
                std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count() << std::endl;
        }
#ifdef HZ_SAVE_TEST_HOOKS
    } else if (name == "barrier") {
        const auto original = Hazel::FileDocument::Read(path);
        unsigned calls = 0;
        Hazel::s_SaveProbe = [&](const auto& target, bool published) {
            Require(!published && target==path, "Wrong barrier stage");
            ++calls;
            Seed(target, "Version: 1\nOwner: Keeper\nSlot: normal\nPayload: external");
        };
        Require(!Write(client,"normal","stale") && calls==1 && Probe::Accepted(client,"normal")=="accepted" &&
                client.Read("normal")=="external", "Missed pre-rename replacement");
        Hazel::s_SaveProbe = {};
        client.Write("normal", "accepted");
        Require(Hazel::FileDocument::Read(path)==original, "Retry failed");
    } else if (name == "uncertain") {
        int failures = 0;
        Hazel::s_SaveProbe = [&](const auto&, bool published) {
            if (published && ++failures == 1) throw std::runtime_error("Transient read error");
        };
        client.Write("normal","verified");
        Require(failures==2 && Probe::Accepted(client,"normal")=="verified", "Transient confirmation");
        Hazel::s_SaveProbe = [](const auto&, bool published) {
            if (published) throw std::runtime_error("Confirmation unavailable");
        };
        Require(!Write(client,"normal","published") && Probe::Accepted(client,"normal")=="verified" &&
                Cold(root,"Keeper","normal").Is("published"), "False success or rollback");
        Hazel::s_SaveProbe = {};
        Require(!Write(client,"normal","retry") && client.Read("normal")=="published", "Blind retry");
        client.Write("normal","accepted");
#endif
    } else throw std::runtime_error("Missing additional control");
}

inline void Run(const std::string& name, const fs::path& root, bool reopen) {
    Require(root.is_absolute(), "Pass an absolute disposable subdirectory");
    if (name == "publish-peer" && !reopen) {
        // Operate only on the waiting process's test-created root.
        Require(fs::is_regular_file(root / ".waiting") && Hazel::FileDocument::Read(root / ".waiting") == "synthetic",
                "Missing cooperative client");
        Require(Cold(root, "Separate", "other").Is("untouched") && Cold(root, "Keeper", "normal").Is("accepted"),
                "Wrong peer test root");
        RuntimeStorage peer;
        const auto before = Snapshot(root, "peer-before");
        for (auto owner : {"Keeper", "keeper"}) {
            bool busy = false;
            try { peer.Configure(root / ".", owner, true); }
            catch (const std::runtime_error& error) {
                std::cout << error.what() << std::endl;
                busy = std::string(error.what()).find("busy") != std::string::npos;
            }
            Require(busy && Snapshot(root, "peer-after") == before, "Peer appeared successful or changed disk");
        }
        return;
    }
    if (!reopen) {
        Require(fs::create_directory(root), "Use a new empty test directory");
        RuntimeStorage unrelated;
        unrelated.Configure(root, "Separate", true);
        unrelated.Write("other", "untouched");
    }
    Require(Cold(root, "Separate", "other").Is("untouched"), "Missing independent control");
    if (reopen) Snapshot(root, "restart");
    if (name=="twins" || name=="mixed" || name=="identity" || name=="dense" || name=="lock-link" ||
        name=="barrier" || name=="uncertain") Additional(root,name,reopen);
    else if (name.rfind("read-", 0) == 0 && name != "read-denied") InvalidCase(root, name, reopen);
    else if (name.rfind("blind-", 0) == 0 || name.rfind("cached-", 0) == 0) InvalidCase(root, name, reopen);
    else if (name == "case-slot" || name == "case-owner" || name == "case-sibling") Spelling(root, name, reopen);
    else if (name == "stale-read" || name == "stale-absent" || name == "stale-cached" || name == "deleted" || name == "peer")
        Competition(root, name, reopen);
    else if (name == "fresh-lower" || name == "opaque") RoundTrip(root, name, reopen);
    else if (name == "lease") {
        const auto path = root / "locks/keeper";
        auto first = Hazel::FileLease::Try(path);
        Require(first && !Hazel::FileLease::Try(path), "Lease contention not detected");
        first.reset();
        Require(fs::exists(path) && bool(Hazel::FileLease::Try(path)), "Released owner poisoned lease");
    } else if (reopen && name == "directory") {
        Require(fs::is_directory(Slot(root)) && !Cold(root, "Keeper", "normal").Accepted && fs::is_regular_file(root / "prior"),
                "Restart changed nonregular destination");
    } else if (reopen) {
        Require(Cold(root, "Keeper", "normal").Is("accepted"), "Restart lost last accepted save");
        if (name == "limits") {
            const std::string key(96, 'K');
            Require(Cold(root, key, key).Is(std::string(65532, 'x') + u8"🚀"), "Restart lost boundary");
        }
    } else if (name == "limits") Limits(root);
    else if (name == "file-link" || name == "hard-link" || name == "owner-link" || name == "dangling" ||
             name == "directory" || name == "read-denied" || name == "write-denied") PathHazard(root, name);
    else if (name == "throw" || name == "stream" || name == "exclusive" || name == "interrupt") Atomic(root, name);
    else throw std::invalid_argument("Unknown storage contract");
    Require(Cold(root, "Separate", "other").Is("untouched"), "Unrelated save changed");
    std::cout << "PASS storage " << name << (reopen ? " restart" : "") << '\n';
}
} // namespace SaveStorage
