// One connection's recording (tooling/capture/Proxy.cs, Session), in the capture tool's format so rebuild, decode and
// the viewer read it like a proxy recording: index.tsv lists every message both ways with its time, sender, type,
// class and size on the wire, and each message the session keeps is written, decrypted, to its own file
// (<number>-<sender>-<type>.bin). Lines starting "# " are notes.
//
// The C# recorder also writes <number>-system.fb and .json beside each star, and <number>-player.json beside each
// player record. These are not written here: the capture tool's decode writes them from the .bin files.
#pragma once

#include "tap.hpp"

#include <chrono>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace hades::watcher {

class Session : public tap::Recorder {
public:
    // Never written to disk: the login (account ID and password), the social login, the login result (the account
    // record), the handshake (keys), and linking a device: the link code asked for, given and entered, and the linked
    // account's login.
    static const std::set<int> &WithheldTypes();

    explicit Session(std::string folder);
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    // A message, or nullopt for one that was not decrypted.
    void Record(const std::string &sender, const std::optional<std::vector<uint8_t>> &plain, int wireBytes) override;
    void Note(const std::string &text) override;
    bool Withholds(int type) const override { return WithheldTypes().count(type) > 0; }
    void Close();

    const std::string &Folder() const { return folder_; }
    int Count();

private:
    std::mutex lock_;
    std::string folder_;
    std::ofstream index_;
    std::chrono::system_clock::time_point opened_ = std::chrono::system_clock::now();
    int count_ = 0;
};

}  // namespace hades::watcher
