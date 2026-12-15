#include "session.hpp"

#include "messages.hpp"
#include "session_export.hpp"
#include "log.hpp"

#include <cstdio>
#include <cerrno>
#include <cstring>
#include <filesystem>

namespace hades::watcher {

const std::set<int> &Session::WithheldTypes() {
    using namespace messages;
    static const std::set<int> types{
        RequestLogin.Type(),           TryLoginWithSocialInfo.Type(),    LoginResult.Type(),
        RequestConnection.Type(),      RequestConnectionResponse.Type(), RequestNewLinkCode.Type(),
        NotifyClientOfLinkCode.Type(), LinkToDeviceWithCode.Type(),      LinkToDeviceWithCodeNoExistingAccount.Type(),
        FoundOtherBoundAccount.Type(),
    };
    return types;
}

Session::Session(std::string folder) : folder_(std::move(folder)) {
    std::filesystem::create_directories(folder_);
    index_.open(folder_ + "/index.tsv");
    index_ << "seconds\tsender\ttype\tclass\tbytes\tfile\n" << std::flush;
}

void Session::Record(const std::string &sender, const std::optional<std::vector<uint8_t>> &plain, int wireBytes) {
    ::hades::game::LockGuard guard(lock_);
    count_++;
    char seconds[32];
    std::snprintf(seconds, sizeof seconds, "%.3f",
                  std::chrono::duration<double>(std::chrono::system_clock::now() - opened_).count());
    if (!plain) {
        index_ << seconds << '\t' << sender << "\t\t(not decrypted)\t" << wireBytes << "\t\n" << std::flush;
        return;
    }
    int type = messages::TypeOf(*plain);
    bool withheld = WithheldTypes().count(type) > 0;
    char file[64];
    std::snprintf(file, sizeof file, "%05d-%s-%d.bin", count_, sender.c_str(), type);
    index_ << seconds << '\t' << sender << '\t' << type << '\t' << messages::NameOf(type) << '\t' << wireBytes << '\t'
           << (withheld ? "(withheld)" : file) << '\n'
           << std::flush;
    if (withheld) return;
    {
        std::ofstream out(folder_ + "/" + file, std::ios::binary);
        out.write((const char *)plain->data(), (std::streamsize)plain->size());
        out.close();
        // Best effort: a message that could not be written is left as it is (the rebuild takes it as a gap), and why
        // goes to the log.
        if (!out) log::Line(std::string("the recording could not write ") + file + ": " + std::strerror(errno));
    }
    char base[32];
    if (type == messages::SolarSystemData.Type()) {
        std::snprintf(base, sizeof base, "%05d-system", count_);
        session_export::TryWriteSystem(*plain, folder_ + "/" + base);
    }
    if (type == messages::FullPlayerUpdate.Type()) {
        std::snprintf(base, sizeof base, "%05d-player", count_);
        session_export::TryWritePlayer(*plain, folder_ + "/" + base);
    }
}

void Session::Note(const std::string &text) {
    ::hades::game::LockGuard guard(lock_);
    index_ << "# " << text << '\n' << std::flush;
}

void Session::Close() {
    ::hades::game::LockGuard guard(lock_);
    index_.close();
}

int Session::Count() {
    ::hades::game::LockGuard guard(lock_);
    return count_;
}

}  // namespace hades::watcher
