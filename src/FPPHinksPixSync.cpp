// fpp-HinksPixSync: bridges HinksPix SD-card show sync and FPP MultiSync.
//
// A HinksPix in "Master" mode plays the playlist on its SD card (MAIN.ply)
// and, before each item, broadcasts two 18-byte UDP packets to port 47331 so
// its "Slave" controllers start the same item at the same second:
//
//   0-3   11 11 11 11              marker
//   4-7   u32 LE seconds since midnight (the Master's clock)
//   8-11  u32 LE fraction of that second, about 1/100 s (0 in packet B)
//   12    hour   13 minute   14 second
//   15    day of week, 1 = Sunday ... 7 = Saturday
//   16    second (0-59) at which the item starts
//   17    playlist item to start, 0 = first
//
// Packet A goes out as the gap before the item starts (the playlist's delay,
// 2 s by default), packet B at the next whole second. Nothing is sent while a
// sequence plays: Slaves free-run from the announced start.
//
// This plugin works the way fpp-LoRa does:
//   - FPP in Remote mode: listens for those packets and plays item N of the
//     chosen FPP playlist as a synced sequence (opened as soon as packet A
//     arrives, started at the announced second), optionally passing it on to
//     other FPP remotes over MultiSync.
//   - FPP in Player mode: announces each sequence of the chosen playlist to
//     HinksPix Slaves, ahead of time when a pause entry precedes it (as the
//     Master's delay does), else as it starts.
//
// Item N is the N-th sequence entry (sequence, or sequence + media) of the
// playlist named in the HinksPixPlaylist setting; pauses and other entries
// are not counted, so the playlist can hold the same sequences as MAIN.ply
// with pauses between them.

#include <fpp-pch.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "common.h"
#include "log.h"
#include "settings.h"
#include "EPollManager.h"
#include "MultiSync.h"
#include "Plugin.h"
#include "Plugins.h"
#include "Timers.h"

static constexpr int HINKS_PORT = 47331;
static constexpr int HINKS_PKT_LEN = 18;
static const char* START_TIMER = "fpp-HinksPixSync start";
static const char* B_TIMER = "fpp-HinksPixSync packet B";

// The sequence entries of a playlist, in order: what HinksPix item N means.
static std::vector<std::string> SequencesOf(const std::string& playlist) {
    std::vector<std::string> out;
    if (playlist.empty()) {
        return out;
    }
    Json::Value root;
    if (!LoadJsonFromFile(FPP_DIR_PLAYLIST("/" + playlist + ".json"), root)) {
        LogWarn(VB_PLUGIN, "HinksPixSync: can't read playlist '%s'\n", playlist.c_str());
        return out;
    }
    for (const auto& e : root["mainPlaylist"]) {
        if (e.isMember("enabled") && !e["enabled"].asBool()) {
            continue;
        }
        std::string type = e["type"].asString();
        if (type != "sequence" && type != "both") {
            continue;
        }
        std::string name = e["sequenceName"].asString();
        if (name.empty()) {
            name = e["sequence"]["sequenceName"].asString();
        }
        if (!name.empty()) {
            out.push_back(name);
        }
    }
    return out;
}

// The sequence a playlist entry (as playlistCallback reports it) plays, or "".
static std::string SequenceOfEntry(const Json::Value& e) {
    std::string type = e["type"].asString();
    if (type == "sequence") {
        return e["sequenceName"].asString();
    }
    if (type == "both") {
        std::string n = e["sequence"]["sequenceName"].asString();
        return n.empty() ? e["sequenceName"].asString() : n;
    }
    return "";
}

class HinksPixSyncPlugin : public FPPPlugins::Plugin,
                           public FPPPlugins::PlaylistEventPlugin,
                           public FPPPlugins::APIProviderPlugin,
                           public MultiSyncPlugin {
public:
    HinksPixSyncPlugin() :
        FPPPlugins::Plugin("fpp-HinksPixSync", true) {
        enabled = settings["HinksPixEnable"] == "1";
        playlist = settings["HinksPixPlaylist"];
        bridge = settings["HinksPixBridge"] == "1";
    }
    virtual ~HinksPixSyncPlugin() {
        closeSockets();
    }

    // ── settings ────────────────────────────────────────────────────────────
    virtual void settingChanged(const std::string& key, const std::string& value) override {
        std::lock_guard<std::mutex> l(lock);
        if (key == "HinksPixPlaylist") {
            playlist = value;
            LogInfo(VB_PLUGIN, "HinksPixSync: playlist now '%s'\n", value.c_str());
        } else if (key == "HinksPixBridge") {
            bridge = value == "1";
            if (bridge && getFPPmode() == REMOTE_MODE) {
                multiSync->OpenControlSockets();
            }
        }
        // HinksPixEnable decides which sockets are open and whether this is
        // registered with MultiSync: that takes an fppd restart.
    }

    // ── lifecycle (as fpp-LoRa) ─────────────────────────────────────────────
    virtual void registerApis() override {
        if (!enabled) {
            return;
        }
        if (getFPPmode() == PLAYER_MODE) {
            sendSock = socket(AF_INET, SOCK_DGRAM, 0);
            int on = 1;
            if (sendSock < 0 || setsockopt(sendSock, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on)) < 0) {
                LogErr(VB_PLUGIN, "HinksPixSync: can't open the broadcast socket: %s\n", strerror(errno));
                closeSockets();
                return;
            }
            multiSync->addMultiSyncPlugin(this);
            registeredSender = true;
            LogInfo(VB_PLUGIN, "HinksPixSync: Player mode, announcing playlist '%s' to HinksPix Slaves\n",
                    playlist.c_str());
        }
    }

    virtual void addControlCallbacks(std::map<int, std::function<bool(int)>>& callbacks) override {
        if (!enabled || getFPPmode() != REMOTE_MODE) {
            return;
        }
        recvSock = socket(AF_INET, SOCK_DGRAM, 0);
        int on = 1;
        setsockopt(recvSock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port = htons(HINKS_PORT);
        if (recvSock < 0 || bind(recvSock, (sockaddr*)&a, sizeof(a)) < 0) {
            LogErr(VB_PLUGIN, "HinksPixSync: can't listen on UDP %d: %s\n", HINKS_PORT, strerror(errno));
            closeSockets();
            return;
        }
        fcntl(recvSock, F_SETFL, fcntl(recvSock, F_GETFL) | O_NONBLOCK);
        callbacks[recvSock] = [this](int) {
            readPackets();
            return false;
        };
        if (bridge) {
            multiSync->OpenControlSockets();
        }
        LogInfo(VB_PLUGIN, "HinksPixSync: Remote mode, following a HinksPix Master on UDP %d, playlist '%s'\n",
                HINKS_PORT, playlist.c_str());
    }

    virtual std::function<bool()> shutdown() override {
        *alive = false;   // pending timers do nothing from here on
        if (registeredSender) {
            multiSync->removeMultiSyncPlugin(this);
            registeredSender = false;
        }
        if (recvSock >= 0) {
            EPollManager::INSTANCE.removeFileDescriptor(recvSock);
        }
        closeSockets();
        return nullptr;
    }

    // ── Remote mode: follow a HinksPix Master ───────────────────────────────
    void readPackets() {
        uint8_t buf[64];
        sockaddr_in from{};
        socklen_t fl = sizeof(from);
        for (;;) {
            ssize_t n = recvfrom(recvSock, buf, sizeof(buf), 0, (sockaddr*)&from, &fl);
            if (n < 0) {
                break;
            }
            if (n != HINKS_PKT_LEN || buf[0] != 0x11 || buf[1] != 0x11 || buf[2] != 0x11 || buf[3] != 0x11) {
                continue;
            }
            onAnnounce(buf, inet_ntoa(from.sin_addr));
        }
    }

    void onAnnounce(const uint8_t* p, const char* from) {
        long long now = GetTimeMS();
        uint32_t frac = p[8] | (p[9] << 8) | (p[10] << 16) | ((uint32_t)p[11] << 24);
        int sec = p[14], startSec = p[16], item = p[17];
        if (sec > 59 || startSec > 59 || frac > 99) {
            LogDebug(VB_PLUGIN, "HinksPixSync: odd packet from %s ignored\n", from);
            return;
        }
        // Wait from here: whole seconds to the start, less how far into the
        // current second this packet was sent.
        int wait = (startSec - sec + 60) % 60;
        long long startAt = now + wait * 1000LL - frac * 10LL;

        std::string seq, pl;
        bool br;
        {
            std::lock_guard<std::mutex> l(lock);
            pl = playlist;
            br = bridge;
        }
        std::vector<std::string> seqs = SequencesOf(pl);
        if (item >= (int)seqs.size()) {
            LogWarn(VB_PLUGIN, "HinksPixSync: %s announced item %d, but playlist '%s' has %d sequence(s)\n",
                    from, item + 1, pl.c_str(), (int)seqs.size());
            return;
        }
        seq = seqs[item];

        // A then B announce the same start: open once, let B refine the time.
        long long key = item * 100 + startSec;
        if (key != lastKey || now - lastKeyAt > 5000) {
            lastKey = key;
            LogInfo(VB_PLUGIN, "HinksPixSync: %s starts item %d (%s) at :%02d, in %lld ms\n",
                    from, item + 1, seq.c_str(), startSec, startAt - now);
            multiSync->OpenSyncedSequence(seq);
            if (br) {
                multiSync->SendSeqOpenPacket(seq);
            }
        }
        lastKeyAt = now;

        auto live = alive;
        Timers::INSTANCE.addTimer(START_TIMER, startAt, [live, seq, br]() {
            if (!*live) {
                return;
            }
            multiSync->StartSyncedSequence(seq);
            multiSync->SyncSyncedSequence(seq, 0, 0);
            if (br) {
                multiSync->SendSeqSyncStartPacket(seq);
                multiSync->SendSeqSyncPacket(seq, 0, 0);
            }
        });
    }

    // ── Player mode: be the HinksPix Master ─────────────────────────────────

    // Each playlist item as it begins. A pause in front of a sequence of the
    // chosen playlist is the HinksPix delay: announce that sequence for when
    // the pause ends, as a HinksPix Master does.
    virtual void playlistCallback(const Json::Value& info, const std::string& action,
                                  const std::string& section, int item) override {
        if (!registeredSender || action != "playing" || section != "MainPlaylist") {
            return;
        }
        const Json::Value& cur = info["currentEntry"];
        if (cur["type"].asString() != "pause") {
            return;
        }
        const Json::Value& list = info["mainPlaylist"];
        int next = item + 1;
        if (next >= (int)list.size()) {
            if (!info["repeat"].asBool()) {
                return;
            }
            next = 0;
        }
        std::string seq = SequenceOfEntry(list[next]);
        double pauseS = cur["duration"].asDouble();
        if (seq.empty() || pauseS <= 0 || pauseS > 59) {
            return;
        }
        announce(seq, GetTimeMS() + (long long)(pauseS * 1000));
    }

    // A sequence started. If the pause before it already announced it, that
    // stands; otherwise announce it now (Slaves catch up at the next second).
    virtual void SendSeqSyncStartPacket(const std::string& filename) override {
        long long now = GetTimeMS();
        if (filename == announcedSeq && llabs(now - announcedAt) < 1500) {
            return;
        }
        announce(filename, now);
    }

    // Tell the Slaves [seq] starts at wall time [startAt] (ms): packet A now,
    // packet B at the next whole second.
    void announce(const std::string& seq, long long startAt) {
        std::string pl;
        {
            std::lock_guard<std::mutex> l(lock);
            pl = playlist;
        }
        std::vector<std::string> seqs = SequencesOf(pl);
        int item = -1;
        for (int i = 0; i < (int)seqs.size(); i++) {
            if (seqs[i] == seq) {
                item = i;
                break;
            }
        }
        if (item < 0) {
            LogDebug(VB_PLUGIN, "HinksPixSync: %s isn't in playlist '%s', not announced\n", seq.c_str(), pl.c_str());
            return;
        }
        if (item > 255) {
            return;
        }
        announcedSeq = seq;
        announcedAt = startAt;
        // HinksPix starts on a whole second: the one nearest to startAt.
        time_t startT = (time_t)((startAt + 500) / 1000);
        struct tm st;
        localtime_r(&startT, &st);
        int startSec = st.tm_sec;

        sendPacket(GetTimeMS(), startSec, item);
        long long nextSec = (GetTimeMS() / 1000 + 1) * 1000;
        if (nextSec < startAt) {
            auto live = alive;
            Timers::INSTANCE.addTimer(B_TIMER, nextSec, [this, live, startSec, item]() {
                if (*live) {
                    sendPacket(GetTimeMS(), startSec, item);
                }
            });
        }
        LogInfo(VB_PLUGIN, "HinksPixSync: announced item %d (%s) for :%02d\n", item + 1, seq.c_str(), startSec);
    }

    void sendPacket(long long nowMS, int startSec, int item) {
        if (sendSock < 0) {
            return;
        }
        time_t t = (time_t)(nowMS / 1000);
        struct tm lt;
        localtime_r(&t, &lt);
        uint32_t sod = lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec;
        uint32_t frac = (uint32_t)((nowMS % 1000) / 10);
        uint8_t p[HINKS_PKT_LEN] = { 0x11, 0x11, 0x11, 0x11 };
        memcpy(&p[4], &sod, 4);    // little-endian on every FPP platform
        memcpy(&p[8], &frac, 4);
        p[12] = lt.tm_hour;
        p[13] = lt.tm_min;
        p[14] = lt.tm_sec;
        p[15] = lt.tm_wday + 1;
        p[16] = startSec;
        p[17] = item;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        a.sin_port = htons(HINKS_PORT);
        if (sendto(sendSock, p, sizeof(p), 0, (sockaddr*)&a, sizeof(a)) < 0) {
            LogWarn(VB_PLUGIN, "HinksPixSync: send failed: %s\n", strerror(errno));
        }
    }

private:
    void closeSockets() {
        if (recvSock >= 0) {
            close(recvSock);
            recvSock = -1;
        }
        if (sendSock >= 0) {
            close(sendSock);
            sendSock = -1;
        }
    }

    std::mutex lock;
    bool enabled = false;
    bool bridge = false;
    std::string playlist;

    int recvSock = -1;
    int sendSock = -1;
    bool registeredSender = false;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);

    long long lastKey = -1;     // last announcement followed (item * 100 + second)
    long long lastKeyAt = 0;
    std::string announcedSeq;   // last sequence announced as Master
    long long announcedAt = 0;
};

// Not FPP_PLUGIN_SUPPORTS_UNLOAD: a start or packet-B timer can still be
// queued in FPP's timer list when the plugin unloads (Timers has no way to
// remove one), so the library has to stay mapped. The timers check `alive`
// and do nothing once shutdown() has run.

extern "C" {
FPPPlugins::Plugin* createPlugin() {
    return new HinksPixSyncPlugin();
}
}
