// The callbacks Logic and client_lib make into the game's front end, for a client with no screen. It keeps what the
// pilot acts on, does what the game's own front end (UnityCallbacks) does that the client library needs, and leaves the
// rest to LogicCallbacks' empty defaults.
//
// Callbacks holds the state and the handling; the game reaches it through hooks on the game's methods that make the
// calls (callbacks_glue.hpp), set up by Use. Most calls come on the thread running
// ClientApplication.Update; the end of a connection can also come from the connection thread.
#pragma once

#include "game.hpp"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace hades::pilot {

namespace game = hades::game;

class Callbacks {
public:
    explicit Callbacks(std::string tables) : tables_(std::move(tables)) {}
    // The game's calls to the pilot's LogicCallbacks then reach no object until another Use.
    ~Callbacks();
    Callbacks(const Callbacks &) = delete;
    Callbacks &operator=(const Callbacks &) = delete;

    // Makes the game's LogicCallbacks.Instance call this object, and the client library's log go to the pilot's.
    void Use();

    // The first reason given for losing the connection: a login result code (LogicMessageLoginResult), 100 plus a
    // LogicMessageDisconnectForReason reason, or a negative network failure.
    std::optional<int> LostReason() const;
    bool ReloadRequested() const;
    bool LoggedIn() const;
    int StarsLoaded() const;
    int64_t QuantumStarId() const;
    // The White Stars the corporation is in now (MatchedStarIds), as the last status gave them.
    std::vector<int64_t> WhiteStarIds() const;
    bool StatusReceived() const;
    bool VisitRefused() const;
    void SetVisitRefused(bool refused);
    std::optional<std::string> LinkRefusal() const;
    void Reset();

    // What the game calls.
    void OnServerConnectionLost(int reason);
    void ReloadGame();
    void OnPlayerLoggedIn();
    void OnSolarSystemDataReceived(game::Object *system);
    void OnWhiteStarSearchStatusRetrieved(game::Object *message);
    // The server sends the tables whose checksums differ from the client's at login, then the client library reloads.
    void SaveCsvFile(const std::string &fileName, const std::string &data);
    // Parameters are not printed: some info types carry other players' names.
    void OnSimpleInfoReceived(const std::string &type, bool error, const std::string &tid);
    void OnCommandFailed(const std::string &tid);
    void OnShipJumpFailed(int failCode);
    void DebugLogMessage(const std::string &message);
    void DebugError(const std::string &message);

    // Exception.ToString starts with the type's full name, such as "System.ObjectDisposedException: Cannot access a
    // disposed object.", which is how the client library's catch blocks pass exceptions to debug_logMessage.
    static bool IsException(const std::string &message);
    // client_lib's own log (ClientLog), first lines only: some lines end in a stack trace. The line it writes at login
    // carries the account ID, which is printed without it.
    static void ClientLogLine(const std::string &message);

private:
    mutable std::mutex lock_;
    std::string tables_;
    std::optional<int> lostReason_;
    bool reloadRequested_ = false;
    bool loggedIn_ = false;
    int starsLoaded_ = 0;
    int64_t quantumStarId_ = 0;
    std::vector<int64_t> whiteStarIds_;
    bool statusReceived_ = false;
    bool visitRefused_ = false;
    std::optional<std::string> linkRefusal_;
};

// The corporation's Quantum Star as the last login's status gave it (Callbacks::QuantumStarId), 0 before any or for
// none: for code that has no Callbacks of its own, such as the viewer's orders.
int64_t LastQuantumStarId();

}  // namespace hades::pilot
