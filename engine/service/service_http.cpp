// The service's two HTTP sides. Both listen on every address inside the container; the container publishes them to
// 127.0.0.1 only.
// - The API (--api): requests as JSON, answers as JSON. GET /api/status; POST and DELETE /api/scan; POST /api/duties;
//   POST and DELETE /api/pause; POST and DELETE /api/quantum; POST /api/force; POST /api/update-ready; GET
//   /api/log?since=<line>. POST /api/force (body: action mining, shipments or artifacts) is also on the viewer's port,
//   for the overlay's buttons (home.js), so the page never calls across ports.
// - The viewer (--view): the home star viewer's page, scripts and art from the --viewer folder, and GET
//   /api/home, the live home document (<out>/live/home.json): 204 when the page already has it (?file=&mtime=), else
//   the document with X-Home-File and X-Home-Mtime.
#include "home_live.hpp"
#include "home_star.hpp"
#include "program_parts.hpp"
#include "shipment_duty.hpp"
#include "log.hpp"
#include "service_parts.hpp"

#include <httplib.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <regex>
#include <sstream>
#include <thread>

#include <sys/stat.h>

namespace hades::pilot::service::parts {

namespace {

namespace fs = std::filesystem;
using Handler = std::function<void(const httplib::Request &, httplib::Response &)>;

const std::regex ArtName(R"(^[A-Za-z0-9 _().,'+-]+$)");

const std::map<std::string, std::pair<std::string, std::string>> ViewerFiles{
    {"/", {"home.html", "text/html"}},           {"/home.js", {"home.js", "text/javascript"}},
    {"/home.css", {"home.css", "text/css"}},     {"/viewer.js", {"viewer.js", "text/javascript"}},
    {"/viewer.css", {"viewer.css", "text/css"}}, {"/art.json", {"art.json", "application/json"}},
    {"/font.ttf", {"font.ttf", "font/ttf"}},
};

// A JSON answer as the C# service writes one (ServiceRequests.Json): indented, with null properties left out, which
// each answer here does by not setting them.
void Send(httplib::Response &response, int status, const Json &body) {
    response.status = status;
    response.set_header("Cache-Control", "no-store");
    response.set_content(Text(body), "application/json");
}

Json Error(const std::string &text) { return Json{{"error", text}}; }

// The body as an object, or an empty one for an empty body or null, as Body<T> gives `new T()`. Anything else that is
// not an object throws, which answers 500 as the C# service's deserializer does.
Json Body(const httplib::Request &request) {
    std::string text = request.body;
    if (std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isspace(c); })) return Json::object();
    Json body = Json::parse(text);
    if (body.is_null()) return Json::object();
    if (!body.is_object()) throw std::invalid_argument("the request body is not a JSON object");
    return body;
}

std::optional<bool> OptionalBool(const Json &body, const char *name) {
    auto found = body.find(name);
    if (found == body.end() || found->is_null()) return std::nullopt;
    if (!found->is_boolean()) throw std::invalid_argument(std::string("\"") + name + "\" has the wrong type");
    return found->get<bool>();
}

std::optional<int> OptionalInt(const Json &body, const char *name) {
    auto found = body.find(name);
    if (found == body.end() || found->is_null()) return std::nullopt;
    if (!found->is_number_integer()) throw std::invalid_argument(std::string("\"") + name + "\" has the wrong type");
    return found->get<int>();
}

std::string Duties() {
    ::hades::game::LockGuard guard(lock);
    auto onOff = [](bool on) { return on ? "on" : "off"; };
    return std::string("mining ") + onOff(requests.Mining) + ", shipments " + onOff(requests.Shipments) + ", drones " +
           onOff(requests.Drones) + ", research " + onOff(requests.Research) + ", " + std::to_string(requests.Reserve) +
           " sector" + (requests.Reserve == 1 ? "" : "s") + " kept for speed-ups";
}

Json Status() {
    ::hades::game::LockGuard guard(lock);
    Time now = utc::Now();
    Json status = Json::object();
    status["activity"] = activity;
    status["inGame"] = inGame.load();
    if (nextLogin > now) status["nextLogin"] = utc::Iso(nextLogin);
    status["holding"] = holding.load();
    status["duties"] = Json{{"mining", requests.Mining},
                            {"shipments", requests.Shipments},
                            {"drones", requests.Drones},
                            {"research", requests.Research},
                            {"reserve", requests.Reserve}};
    if (requests.PausedUntil) status["pausedUntil"] = utc::Iso(*requests.PausedUntil);
    if (requests.QuantumUntil) status["quantumUntil"] = utc::Iso(*requests.QuantumUntil);
    if (requests.FlareStart) {
        status["flare"] = Json{{"start", utc::Iso(*requests.FlareStart)},
                               {"end", utc::Iso(*requests.FlareEnd)},
                               {"readAt", requests.FlareReadAt ? Json(utc::Iso(*requests.FlareReadAt)) : Json()},
                               {"prep", policy::InFlarePrep(requests.FlareStart, now)}};
    }
    if (requests.Scan) {
        ::hades::game::LockGuard progressGuard(::hades::pilot::scan::progressLock);
        Json shown = Json::object();
        shown["settings"] = ToJson(*requests.Scan);
        shown["started"] = scan ? scan->Started : false;
        if (scan && scan->Planned) shown["planned"] = *scan->Planned;
        if (scan && scan->FinishAt) shown["finishAt"] = utc::Iso(*scan->FinishAt);
        std::optional<Time> nextRoll;
        int rollsLeft = 0;
        if (scan) {
            for (Time roll : scan->RollsAt) {
                if (roll <= now) continue;
                rollsLeft++;
                if (!nextRoll || roll < *nextRoll) nextRoll = roll;
            }
        }
        if (nextRoll) shown["nextRollAt"] = utc::Iso(*nextRoll);
        shown["rollsLeft"] = rollsLeft;
        status["scan"] = shown;
    }
    status["log"] = log::Since(log::Count() - 15).second;
    return status;
}

void AskScan(httplib::Response &response, const ScanSettings &settings) {
    if (!home_star::Cell(settings.Hex)) {
        Send(response, 400, Error("hex " + std::to_string(settings.Hex) + " is not in a home star (1 to 36)"));
        return;
    }
    {
        ::hades::game::LockGuard guard(lock);
        if (requests.Scan) {
            Send(response, 409, Error("a scan of hex " + std::to_string(requests.Scan->Hex) + " is asked for already"));
            return;
        }
        scan = std::make_shared<::hades::pilot::scan::ScanProgress>();
        lastScan = nullptr;
        LoginAt(utc::Now());
    }
    // The login under way ends, so the scan's starts now; the scan job itself refuses one while an artifact sits on a
    // planet or moon that its trips cannot take to the research station (ArtifactsBlockStart), which the log then says.
    ChangeRequests([&](ServiceRequests &r) { r.Scan = settings; }, true);
    log::Line("service: a scan of hex " + std::to_string(settings.Hex) + " was asked for" +
              (settings.DryRun ? " (dry run)" : ""));
    Send(response, 202, Status());
}

void CancelScan(httplib::Response &response) {
    {
        ::hades::game::LockGuard guard(lock);
        if (!requests.Scan) {
            Send(response, 404, Error("no scan is asked for"));
            return;
        }
        ::hades::game::LockGuard progressGuard(::hades::pilot::scan::progressLock);
        if (scan && scan->Started) {
            Send(response, 409,
                 Error("the scan of hex " + std::to_string(requests.Scan->Hex) +
                       " has started in the game, which cannot stop it"));
            return;
        }
        scan = nullptr;
        lastScan = nullptr;
        home_live::SetPlannedScan(std::nullopt);
        LoginAt(utc::Now());
    }
    ChangeRequests([](ServiceRequests &r) { r.Scan = std::nullopt; }, true);
    log::Line("service: the scan was cancelled before it started");
    Send(response, 200, Status());
}

void Pause(httplib::Response &response, int minutes) {
    if (minutes <= 0) {
        Send(response, 400, Error("a pause takes a number of minutes above 0"));
        return;
    }
    Time now = utc::Now();
    Time asked = now + utc::Minutes(minutes);
    Time until;
    {
        ::hades::game::LockGuard guard(lock);
        ::hades::game::LockGuard progressGuard(::hades::pilot::scan::progressLock);
        until = policy::PauseEnd(asked, requests.Scan && scan, scan ? scan->RollsAt : std::vector<Time>{},
                                 scan ? scan->FinishAt : std::nullopt, now, scan ? scan->ActionAt(now) : std::nullopt);
    }
    ChangeRequests([&](ServiceRequests &r) { r.PausedUntil = until; }, true);
    log::Line("service: paused until " + utc::HourMinute(until) + "Z" +
              (until < asked ? " (early, for the scan's next roll)" : ""));
    Send(response, 200, Json{{"pausedUntil", utc::Iso(until)}, {"endsEarly", until < asked}});
}

// Whether a restart now would miss nothing: no visit under way or due outside a scan, no roll within
// policy::UpdateMargin and no run flying. It answers at once; when not ready the answer says why and the caller asks
// again. When ready, the service starts no login until the restart comes, or for HoldLongest at most.
void UpdateReady(httplib::Response &response) {
    std::vector<Time> rolls;
    bool visiting;
    {
        ::hades::game::LockGuard guard(lock);
        ::hades::game::LockGuard progressGuard(::hades::pilot::scan::progressLock);
        // A brake's park and pickup count as rolls here: a restart then could miss them.
        if (requests.Scan && scan) {
            rolls = scan->RollsAt;
            if (scan->Brake) {
                rolls.push_back(scan->Brake->ParkBy);
                rolls.push_back(scan->Brake->PickupAt);
            }
        }
        // Outside a scan a login is a visit of a minute or two, cut short by a restart; one is due when the next
        // login has come, such as straight after a button asks for one (Force).
        visiting = !requests.Scan && (inGame || nextLogin <= utc::Now());
    }
    if (visiting) {
        Send(response, 200, Json{{"ready", false}, {"reason", "a visit is under way or due"}});
        return;
    }
    if (!policy::SafeToRestart(rolls, utc::Now())) {
        Send(response, 200, Json{{"ready", false}, {"reason", "a planned roll is less than 10 minutes away"}});
        return;
    }
    if (ShipmentDuty *shipping = program::parts::activeShipping.load(); shipping && shipping->Flying()) {
        Send(response, 200, Json{{"ready", false}, {"reason", "a run is flying"}});
        return;
    }
    holdUntil = utc::Now() + HoldLongest;
    holding = true;
    changes++;
    log::Line("service: ready for an update; starting no login for 10 minutes");
    Send(response, 200, Json{{"ready", true}});
}

// A duty now (the overlay's buttons): logged out, a login now, whose visit does all three (or the scan's login, which
// does shipments and artifacts); logged in, the shipment duty's check or artifact trip at once. Mining is refused
// during a scan: one asked for with --mining yes keeps the Miner at work itself, and in one without, a mined field
// would roll the counter when it grows back, which its plan does not count. Everything is refused while paused.
void Force(httplib::Response &response, const std::optional<std::string> &action) {
    if (action != "mining" && action != "shipments" && action != "artifacts") {
        Send(response, 400, Error("the action is mining, shipments or artifacts"));
        return;
    }
    std::string answer;
    {
        ::hades::game::LockGuard guard(lock);
        if (requests.PausedUntil && *requests.PausedUntil > utc::Now()) {
            Send(response, 409, Error("paused until " + utc::HourMinute(*requests.PausedUntil) + "Z; resume first"));
            return;
        }
        if (action == "mining" && requests.Scan) {
            std::string hex = std::to_string(requests.Scan->Hex);
            Send(response, 409,
                 Error(requests.Scan->Mining
                           ? "a scan of hex " + hex + " is under way and keeps the Miner at work itself"
                           : "a scan of hex " + hex +
                                 " is under way: no mining, since a mined field rolls the counter when it grows "
                                 "back; a scan asked for with --mining yes mines through it"));
            return;
        }
        if (!inGame) {
            LoginAt(utc::Now());
            answer = "logging in now";
        } else if (action == "mining") {
            answer = "a visit is under way, and it gives the Miner a program whenever an asteroid holds hydrogen";
        } else if (ShipmentDuty *shipping = program::parts::activeShipping.load()) {
            if (action == "shipments") {
                shipping->AskCheck();
            } else {
                shipping->AskTrip();
            }
            answer = action == "shipments" ? "a shipment check now" : "an artifact trip now, if one can fly";
        } else {
            Send(response, 409, Error("shipments are switched off"));
            return;
        }
    }
    changes++;
    log::Line("service: " + *action + " asked for: " + answer);
    Send(response, 202, Json{{"note", answer}});
}

std::optional<std::string> ForceAction(const httplib::Request &request) {
    Json body = Body(request);
    auto found = body.find("action");
    if (found == body.end() || found->is_null()) return std::nullopt;
    if (!found->is_string()) throw std::invalid_argument("\"action\" has the wrong type");
    return found->get<std::string>();
}

void Api(const httplib::Request &request, httplib::Response &response) {
    const std::string &method = request.method, &path = request.path;
    if (method == "GET" && path == "/api/status") {
        Send(response, 200, Status());
    } else if (method == "POST" && path == "/api/scan") {
        AskScan(response, ScanSettingsFrom(Body(request)));
    } else if (method == "DELETE" && path == "/api/scan") {
        CancelScan(response);
    } else if (method == "POST" && path == "/api/duties") {
        Json body = Body(request);
        auto mining = OptionalBool(body, "mining"), shipments = OptionalBool(body, "shipments"),
             drones = OptionalBool(body, "drones"), research = OptionalBool(body, "research");
        auto reserve = OptionalInt(body, "reserve");
        ChangeRequests(
            [&](ServiceRequests &r) {
                r.Mining = mining.value_or(r.Mining);
                r.Shipments = shipments.value_or(r.Shipments);
                r.Drones = drones.value_or(r.Drones);
                r.Research = research.value_or(r.Research);
                r.Reserve = std::max(0, reserve.value_or(r.Reserve));
            },
            false);
        log::Line("service: duties " + Duties());
        Send(response, 200, Status());
    } else if (method == "POST" && path == "/api/pause") {
        Pause(response, OptionalInt(Body(request), "minutes").value_or(0));
    } else if (method == "DELETE" && path == "/api/pause") {
        ChangeRequests([](ServiceRequests &r) { r.PausedUntil = std::nullopt; }, false);
        log::Line("service: the pause was ended");
        Send(response, 200, Status());
    } else if (method == "POST" && path == "/api/quantum") {
        // Watch the Quantum Star for so many minutes from now; a visit under way finishes first.
        int minutes = OptionalInt(Body(request), "minutes").value_or(0);
        if (minutes <= 0) {
            Send(response, 400, Error("a Quantum Star watch takes a number of minutes above 0"));
        } else {
            Time until = utc::Now() + utc::Minutes(minutes);
            ChangeRequests([&](ServiceRequests &r) { r.QuantumUntil = until; }, false);
            LoginAt(utc::Now());
            log::Line("service: watching the Quantum Star until " + utc::HourMinute(until) + "Z");
            Send(response, 200, Status());
        }
    } else if (method == "DELETE" && path == "/api/quantum") {
        ChangeRequests([](ServiceRequests &r) { r.QuantumUntil = std::nullopt; }, true);
        LoginAt(utc::Now());
        log::Line("service: the Quantum Star watch was ended");
        Send(response, 200, Status());
    } else if (method == "POST" && path == "/api/update-ready") {
        UpdateReady(response);
    } else if (method == "POST" && path == "/api/force") {
        Force(response, ForceAction(request));
    } else if (method == "GET" && path == "/api/log") {
        int since = log::Count() - 50;
        if (request.has_param("since")) {
            try {
                size_t used = 0;
                std::string text = request.get_param_value("since");
                int asked = std::stoi(text, &used);
                if (used == text.size()) since = asked;
            } catch (const std::exception &) {
            }
        }
        auto [last, lines] = log::Since(since);
        Send(response, 200, Json{{"last", last}, {"lines", lines}});
    } else {
        Send(response, 404, Error("no " + method + " " + path));
    }
}

void SendFile(httplib::Response &response, const fs::path &file, const std::string &type) {
    std::ifstream in(file, std::ios::binary);
    if (!fs::is_regular_file(file) || !in) {
        response.status = 404;
        return;
    }
    std::stringstream bytes;
    bytes << in.rdbuf();
    response.status = 200;
    response.set_content(bytes.str(), type);
}

// The file's last write time as .NET ticks (File.GetLastWriteTimeUtc().Ticks), which the page sends back as is.
std::string Mtime(const fs::path &file) {
    struct stat status{};
    if (stat(file.c_str(), &status) != 0) throw std::runtime_error("could not read the time of " + file.string());
    int64_t ticks = (int64_t)status.st_mtim.tv_sec * 10'000'000 + status.st_mtim.tv_nsec / 100;
    return std::to_string(ticks + 621'355'968'000'000'000LL);
}

void LiveHome(const httplib::Request &request, httplib::Response &response, const fs::path &file) {
    if (!fs::exists(file)) {
        Send(response, 200, Json{{"none", true}});
        return;
    }
    std::string mtime = Mtime(file);
    std::string name = file.filename().string();
    if (request.get_param_value("mtime") == mtime && request.get_param_value("file") == name) {
        response.status = 204;
        response.set_header("Cache-Control", "no-store");
        return;
    }
    std::ifstream in(file, std::ios::binary);
    std::stringstream bytes;
    bytes << in.rdbuf();
    response.status = 200;
    response.set_header("Cache-Control", "no-store");
    response.set_header("X-Home-File", name);
    response.set_header("X-Home-Mtime", mtime);
    response.set_content(bytes.str(), "application/json");
}

void Viewer(const httplib::Request &request, httplib::Response &response, const std::string &viewerFolder,
            const std::string &outFolder) {
    // The path as sent, percent signs undone, as the C# service reads Url.AbsolutePath and unescapes the name.
    const std::string &path = request.path;
    if (request.method == "POST" && path == "/api/force") {
        Force(response, ForceAction(request));
        return;
    }
    if (path == "/api/home") {
        LiveHome(request, response, fs::path(outFolder) / "live" / "home.json");
        return;
    }
    if (auto known = ViewerFiles.find(path); known != ViewerFiles.end()) {
        SendFile(response, fs::path(viewerFolder) / known->second.first, known->second.second);
        return;
    }
    for (std::string prefix : {"/art/", "/planet/", "/tex/"}) {
        if (path.size() <= prefix.size() + 4 || path.rfind(prefix, 0) != 0 || !path.ends_with(".png")) continue;
        std::string name = path.substr(prefix.size(), path.size() - prefix.size() - 4);
        if (std::regex_match(name, ArtName) && name.find("..") == std::string::npos) {
            std::string folder = prefix.substr(1, prefix.size() - 2);
            SendFile(response, fs::path(viewerFolder) / folder / (name + ".png"), "image/png");
            return;
        }
    }
    response.status = 404;
}

// Listens on every address on its own thread. A POST or PUT with no Content-Length that is not chunked (curl -X
// POST with no -d) is answered 411 and not handled, as the C# service's listener does. A handler that throws is
// logged and answered 500 with the error.
void Listen(int port, Handler handle) {
    auto server = std::make_shared<httplib::Server>();
    server->set_pre_routing_handler([](const httplib::Request &request, httplib::Response &response) {
        bool chunked = httplib::detail::case_ignore::equal(request.get_header_value("Transfer-Encoding"), "chunked");
        if ((request.method == "POST" || request.method == "PUT") && !request.has_header("Content-Length") &&
            !chunked) {
            response.status = 411;
            return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });
    Handler guarded = [handle](const httplib::Request &request, httplib::Response &response) {
        try {
            handle(request, response);
        } catch (const std::exception &error) {
            log::Line("LOCAL: the HTTP request " + request.method + " " + request.path + " failed: " + error.what());
            Send(response, 500, Error(error.what()));
        }
    };
    server->Get(".*", guarded);
    server->Post(".*", guarded);
    server->Put(".*", guarded);
    server->Delete(".*", guarded);
    server->Patch(".*", guarded);
    server->Options(".*", guarded);
    if (!server->bind_to_port("0.0.0.0", port))
        throw std::runtime_error("could not listen on port " + std::to_string(port));
    std::thread([server] { server->listen_after_bind(); }).detach();
}

}  // namespace

std::optional<Json> ControlAnswer(const std::string &op, const Json &) {
    if (op == "status") return Status();
    if (op == "stop") {
        program::parts::stopping = true;
        changes++;
        log::Line("service: the login under way was asked to end");
        return Json{{"stopping", true}};
    }
    throw std::invalid_argument("no operation " + op);
}

void StartHttp(int apiPort, int viewPort, const std::string &viewerFolder, const std::string &outFolder) {
    Listen(apiPort, Api);
    if (!viewerFolder.empty()) {
        Listen(viewPort, [viewerFolder, outFolder](const httplib::Request &request, httplib::Response &response) {
            Viewer(request, response, viewerFolder, outFolder);
        });
    }
}

}  // namespace hades::pilot::service::parts
