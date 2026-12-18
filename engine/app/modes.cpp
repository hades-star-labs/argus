// The pilot's modes, by name: the command line's first argument picks one (serve, mine, home, fastforward, ...),
// each installing the hooks it needs and running its job or the service.
#include "modes.hpp"

#include "program.hpp"
#include "program_parts.hpp"
#include "callbacks.hpp"
#include "callbacks_glue.hpp"
#include "game.hpp"
#include "game_names.hpp"
#include "home_live.hpp"
#include "fast_forward.hpp"
#include "mining.hpp"
#include "rebuild.hpp"
#include "scan_job.hpp"
#include "service.hpp"
#include "log.hpp"
#include "messages.hpp"
#include "outcomes.hpp"
#include "session.hpp"
#include "tap.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>

namespace hades::pilot::program {

using namespace parts;

namespace {

const char *const Usage =
    "usage: argus-pilot link|run|scan|mine|home|serve|fastforward --state <folder> [--code <link code>] [--out "
    "<folder>] "
    "[--star <star id>] [--hex <n>] [--want <planet type>|empty] [--toward <n>[,<n>]|<planet type>] [--wait <minutes>] "
    "[--max-crystals <n>] [--counter <n>] [--face yes|smile] [--shipments yes|no] [--mining yes|no] [--reserve <n>] "
    "[--every <minutes>] [--jitter <minutes>] [--once yes] [--dry-run yes] [--windows <start>/<end>,...] "
    "[--viewer <folder>] [--api <port>] [--view <port>] [--plan <folder>] [--idle yes] [--control <fd> [--driven yes]]";

}  // namespace

namespace {

// `fastforward --in <session folder> [--star <star id>]`: the time away before each visit of a recorded session, as
// the game fast-forwards it (fast_forward.cpp), on the data tables the session names; each visit's file is kept only
// when the client's checksums matched the rebuild, or when it sent none.
int FastForwardSession(const std::string &sessionFolder, std::optional<int64_t> starId) {
    std::ifstream index(std::filesystem::path(sessionFolder) / "index.tsv");
    std::string note;
    std::getline(index, note);
    std::getline(index, note);
    size_t at = note.find("tables/");
    if (!index || at == std::string::npos) {
        std::cout << "no tables named in " << sessionFolder << "/index.tsv" << std::endl;
        return 2;
    }
    std::string named = note.substr(at, note.find_first_of(" ;", at) - at);
    std::string trimmed = sessionFolder.substr(0, sessionFolder.find_last_not_of('/') + 1);
    std::string tables = (std::filesystem::path(trimmed).parent_path() / named).string();
    std::string scratch = (std::filesystem::temp_directory_path() / "watcher-fastforward-csv").string();
    std::filesystem::create_directories(scratch);
    static Callbacks callbacks(scratch);
    callbacks.Use();
    game::Handle app(parts::NewApp(tables));
    int64_t star = starId ? *starId : rebuild::FirstStar(sessionFolder);
    if (star == 0) {
        std::cout << "no star in " << sessionFolder << std::endl;
        return 2;
    }
    std::vector<std::string> kept = fast_forward::Write(sessionFolder, star, true);
    if (kept.empty()) {
        std::cout << "no time away kept (none to fast-forward, or the checksums did not all match)" << std::endl;
    } else {
        std::cout << "kept ";
        for (size_t i = 0; i < kept.size(); i++) {
            std::cout << (i ? ", " : "") << std::filesystem::path(kept[i]).filename().string();
        }
        std::cout << std::endl;
    }
    return 0;
}

}  // namespace

int Main(const std::vector<std::string> &args) {
    if (args.empty() || args.size() % 2 == 0) {
        std::cerr << Usage << std::endl;
        return 2;
    }
    std::map<std::string, std::string> options;
    for (size_t i = 1; i + 1 < args.size(); i += 2) options[args[i]] = args[i + 1];
    auto option = [&](const char *name) -> std::optional<std::string> {
        auto found = options.find(name);
        return found == options.end() ? std::nullopt : std::optional(found->second);
    };
    auto state = option("--state");
    if (!state) {
        std::cerr << Usage << std::endl;
        return 2;
    }
    if (args[0] == "fastforward" && option("--in")) {
        return FastForwardSession(*option("--in"),
                                  option("--star") ? std::optional(std::stoll(*option("--star"))) : std::nullopt);
    }
    // The client's own LogicCallbacks.Instance, set before any client is made: its constructor calls OnStartup.
    static Callbacks callbacks(*state + "/csv");
    callbacks.Use();
    // The home account is played on an Android phone, whose game logs in with the account's ID and password
    // (LoginFlow_Android.OnConnectionToServerSucceeded), so the pilot reports that platform too.
    AppPlatform.Write(nullptr, game::Call([] { return PlatformAndroid.As<uint8_t>()(); }));
    struct sigaction action{};
    action.sa_handler = Stop;
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGINT, &action, nullptr);

    if (args[0] == "link" && option("--code")) {
        tap::Install(tap::LinkTypes());
        return Link(*state, *option("--code"), callbacks);
    }
    if (args[0] == "scan" && option("--out") && option("--hex")) {
        bool dryRun = option("--dry-run").has_value();
        bool shipments = option("--shipments").value_or("no") == "yes";
        bool mining = option("--mining").value_or("no") == "yes";
        tap::Install(tap::WatchTypes());
        tap::SetHomeStarCommandTypes(dryRun ? tap::Commands{} : tap::ScanJobCommands(shipments, mining));
        home_live::Install();
        outcomes::Install();
        log::SetFolder(*option("--out"));
        std::optional<std::vector<std::string>> toward;
        if (auto text = option("--toward")) {
            toward.emplace();
            size_t at = 0;
            while (true) {
                size_t comma = text->find(',', at);
                toward->push_back(text->substr(at, comma == std::string::npos ? std::string::npos : comma - at));
                if (comma == std::string::npos) break;
                at = comma + 1;
            }
        }
        std::string face = option("--face").value_or("no");
        int result = scan::ScanSector(
            *state, *option("--out"), std::stoi(*option("--hex")), option("--want"), toward,
            option("--wait") ? std::stoi(*option("--wait")) : 0,
            option("--max-crystals") ? std::stoi(*option("--max-crystals")) : 0, dryRun, shipments,
            option("--counter") ? std::optional(std::stoi(*option("--counter"))) : std::nullopt,
            face == "yes" || face == "smile", option("--allow-planet-artifacts").value_or("no") == "yes", callbacks,
            nullptr, mining, std::nullopt, face == "smile");
        home_live::SetPlannedScan(std::nullopt);
        return result;
    }
    if (args[0] == "mine" && option("--out")) {
        bool dryRun = option("--dry-run").has_value();
        tap::Install(tap::WatchTypes());
        tap::SetHomeStarCommandTypes(dryRun ? tap::Commands{} : tap::MineCommands);
        home_live::Install();
        outcomes::Install();
        log::SetFolder(*option("--out"));
        mining::reserve = option("--reserve") ? std::stoi(*option("--reserve")) : mining::DefaultReserve;
        return Mine(*state, *option("--out"),
                    option("--every") ? std::stoi(*option("--every")) : DefaultMineEveryMinutes,
                    option("--jitter") ? std::stoi(*option("--jitter")) : DefaultMineJitterMinutes,
                    option("--once").has_value(), dryRun, option("--mining").value_or("yes") != "no",
                    option("--shipments").value_or("yes") != "no",
                    option("--first-in") ? std::stoi(*option("--first-in")) : 0, callbacks);
    }
    if (args[0] == "serve" && option("--out")) {
        tap::Install(tap::WatchTypes());
        home_live::Install();
        fast_forward::Install();
        // The scan plan (scan_preview.cpp), for the viewer's preview of the next scan.
        home_live::SetPlanFolder(option("--plan"));
        outcomes::Install();
        log::SetFolder(*option("--out"));
        if (option("--driven").value_or("no") == "yes") {
            if (!option("--control")) throw std::invalid_argument("--driven yes needs --control <fd>");
            return service::Driven(*state, *option("--out"), option("--dry-run").value_or("no") == "yes", callbacks,
                                   std::stoi(*option("--control")));
        }
        return service::Serve(*state, *option("--out"), option("--viewer").value_or(""),
                              option("--api") ? std::stoi(*option("--api")) : service::DefaultApiPort,
                              option("--view") ? std::stoi(*option("--view")) : service::DefaultViewPort,
                              option("--dry-run").value_or("no") == "yes", option("--idle").value_or("no") == "yes",
                              callbacks,
                              option("--control") ? std::optional(std::stoi(*option("--control"))) : std::nullopt);
    }
    if (args[0] == "home" && option("--out") && option("--windows")) {
        tap::Install(tap::WatchTypes());
        tap::SetHomeStarCommandTypes({});
        home_live::Install();
        outcomes::Install();
        log::SetFolder(*option("--out"));
        return WatchHome(*state, *option("--out"), *option("--windows"), callbacks);
    }
    if (args[0] == "run" && option("--out")) {
        tap::Install(tap::WatchTypes());
        home_live::Install();
        outcomes::Install();
        log::SetFolder(*option("--out"));
        int64_t star = option("--star") ? std::stoll(*option("--star")) : 0;
        return Run(*state, *option("--out"), star, callbacks);
    }
    std::cerr << Usage << std::endl;
    return 2;
}

}  // namespace hades::pilot::program
