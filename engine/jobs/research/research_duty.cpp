#include "research_duty.hpp"

#include "dotnet_format.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "log.hpp"
#include "pace.hpp"
#include "rules.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <vector>

namespace hades::watcher {

namespace {

using namespace objects;
using game::Object;

const char *const ResearchLeft = "the collected research leaving the research station within 30 s";
constexpr utc::Ticks LeftWait = utc::Seconds(30);
// How long after a collection a change in stored credits counts as its payment.
constexpr utc::Ticks PayoutWait = utc::Seconds(30);
// The next try when the station still shows the research after a collection was sent.
constexpr utc::Ticks RetryAfter = utc::Seconds(45);

const game::MethodName ReadyToCollectCount{LogicResearchComponent, "GetNumItemsReadyToCollect", 0};
const game::FieldName ResearchItems{LogicResearchComponent, "m_lstResearchItems"};
const game::ClassName ResearchItem{LogicResearchComponent, "ResearchItem"};
const game::FieldName ItemArtifact{ResearchItem, "Artifact"};
const game::FieldName ItemReady{ResearchItem, "readyToCollect"};
const game::ClassName LogicEconomyManager{"Logic", "Logic", "LogicEconomyManager"};
const game::FieldName MaxBCStorage{LogicEconomyManager, "MaxBCStorage"};
const game::MethodName GetStoredBC{LogicEconomyManager, "get_StoredBC", 0};
const game::ClassName ClaimResearch{"Logic", "Logic", "LogicCommandClaimResearchedArtifactRewards"};
const game::MethodName NewClaimResearch{ClaimResearch, ".ctor", 2};
const game::MethodName GetPlayerId{names::LogicPlayer, "get_Id", 0};

int Stored(Object *economy) { return game::Run<int>(GetStoredBC, economy); }

}  // namespace

ResearchDuty::ResearchDuty(Send send, bool dryRun, std::string state)
    : send_(std::move(send)), dryRun_(dryRun), state_(std::move(state)), payouts_(ReadPayouts(state_)) {}

int ResearchDuty::Payout(int level) const {
    auto found = payouts_.find(level);
    if (found != payouts_.end()) return found->second;
    if (payouts_.empty()) return DefaultPayout;
    int most = payouts_.begin()->second;
    for (auto &[key, credits] : payouts_) most = std::max(most, credits);
    return most;
}

void ResearchDuty::Step(Object *system, Object *player, utc::Ticks now, int creditsComing) {
    Object *economy = Economy(player);
    int64_t playerId = game::Run<int64_t>(GetPlayerId, player);
    if (collected_) {
        if (game::Run<int>(ReadyToCollectCount, collected_.Get()) <= readyAfter_) {
            collected_ = game::Handle();
        } else if (now > leftBy_) {
            log::Line(std::string("LOCAL: no sign of ") + ResearchLeft);
            collected_ = game::Handle();
        }
    }
    if (paying_) WatchPayment(economy, now);
    Object *strategic = strategic_artifact::Find(system, playerId).ship;
    if (strategic_artifact::AtResearchStation(system, strategic)) {
        if (!strategicNoted_) {
            log::Line("the strategic artifact is aboard transport " + std::to_string(ObjectId(strategic)) +
                      " at the research station, which takes it into a free slot: collecting no research until the "
                      "transport leaves");
            strategicNoted_ = true;
        }
        pending_ = false;
        return;
    }
    strategicNoted_ = false;
    Object *station = nullptr;
    for (Object *item : StaticObjects(system)) {
        if (!game::IsA(item, LogicSpaceBuilding) || Owner(item) != playerId) continue;
        Object *research = Component(item, LogicResearchComponent);
        if (research && game::Run<int>(ReadyToCollectCount, research) > 0) {
            station = item;
            break;
        }
    }
    if (!station || collected_ || paying_) {
        pending_ = !dryRun_ && (station || collected_ || paying_);
        if (!station) {
            collectAt_.reset();
            heldCount_ = 0;
        }
        return;
    }

    Object *research = Component(station, LogicResearchComponent);
    struct Ready {
        int Slot, Level;
    };
    std::vector<Ready> ready;
    auto *items = ResearchItems.Read<game::List<Object *> *>(research);
    if (!items) throw std::invalid_argument("a research station has no list of research items");
    for (int slot = 0; slot < items->size; slot++) {
        Object *item = items->items->m_Items[slot];
        Object *artifact = ItemArtifact.Read<Object *>(item);
        if (!ItemReady.Read<bool>(item) || !artifact) continue;
        Object *description = Artifact(artifact);
        ready.push_back({slot, (description ? ArtifactLevel(artifact) : -1) + 1});
    }
    if (ready.empty()) {
        pending_ = false;
        return;
    }
    int maxStorage = MaxBCStorage.Read<int>(economy);
    int room = maxStorage - Stored(economy) - creditsComing;
    int all = 0;
    for (const Ready &item : ready) all += Payout(item.Level);
    struct Collect {
        int Slot, Count, Estimate;
    };
    std::optional<Collect> collect;
    if (all <= room) {
        collect = Collect{-1, (int)ready.size(), all};
    } else {
        for (const Ready &item : ready) {
            if (Payout(item.Level) <= room) {
                collect = Collect{item.Slot, 1, Payout(item.Level)};
                break;
            }
        }
    }
    if (!collect) {
        pending_ = false;
        collectAt_.reset();
        if (heldCount_ != (int)ready.size()) {
            heldCount_ = (int)ready.size();
            log::Line("holding " + std::to_string(ready.size()) + " finished research: it would bring " +
                      std::to_string(all) + " credits, and the credit storage (" + std::to_string(maxStorage) +
                      ") has room for " + std::to_string(std::max(room, 0)) +
                      (creditsComing > 0 ? " with " + std::to_string(creditsComing) + " on the way" : ""));
        }
        return;
    }
    heldCount_ = 0;
    pending_ = !dryRun_;
    if (!collectAt_) {
        collectAt_ = now + pace::HumanPause(pace::BeforeOrder);
        return;
    }
    if (now < *collectAt_) return;
    auto [slot, count, estimate] = *collect;
    collectAt_ = now + RetryAfter;
    std::string what = slot == -1 ? std::to_string(count) + " finished research at the research station"
                                  : "1 of " + std::to_string(ready.size()) +
                                        " finished research at the research station (the credit storage has room "
                                        "for no more)";
    if (dryRun_) {
        if (!dryRunNoted_) {
            log::Line("would collect " + what + " (dry run)");
            dryRunNoted_ = true;
        }
        return;
    }
    log::Line("collecting " + what);
    game::Handle claim(ClaimResearch.Get().CreateNewInstance());
    game::Run<void>(NewClaimResearch, claim.Get(), station, slot);
    if (!send_(claim.Get())) {
        log::Line("LOCAL: the client would not send the collection");
        return;
    }
    std::vector<int> levels;
    for (const Ready &item : ready) {
        if ((slot == -1 || item.Slot == slot) && std::find(levels.begin(), levels.end(), item.Level) == levels.end()) {
            levels.push_back(item.Level);
        }
    }
    collected_ = game::Handle(research);
    readyAfter_ = (int)ready.size() - count;
    leftBy_ = now + LeftWait;
    paying_ = true;
    creditsBefore_ = Stored(economy);
    paidCount_ = count;
    paidLevel_ = levels.size() == 1 ? std::optional(levels[0]) : std::nullopt;
    payoutBy_ = now + PayoutWait;
    creditsOnTheWay_ = estimate;
}

// The first change in stored credits after a collection is its payment.
void ResearchDuty::WatchPayment(Object *economy, utc::Ticks now) {
    int stored = Stored(economy);
    if (stored == creditsBefore_) {
        if (now > payoutBy_) {
            log::Line("no credits showed within " + dotnet::Whole(std::chrono::duration<double>(PayoutWait).count()) +
                      " s of collecting the research");
            paying_ = false;
            creditsOnTheWay_ = 0;
        }
        return;
    }
    paying_ = false;
    creditsOnTheWay_ = 0;
    int paid = stored - creditsBefore_;
    if (paid <= 0) {
        log::Line("stored credits changed by " + std::to_string(paid) +
                  " after collecting the research, which is no payment for it");
        return;
    }
    bool filled = stored >= MaxBCStorage.Read<int>(economy);
    log::Line("the research paid " + std::to_string(paid) + " credits" +
              (paidCount_ > 1 ? ", " + std::to_string(paid / paidCount_) + " an artifact" : "") +
              (filled ? " and filled the credit storage" : ""));
    if (filled || !paidLevel_) return;
    int level = *paidLevel_;
    int each = paid / paidCount_;
    auto known = payouts_.find(level);
    if (known != payouts_.end() && known->second == each) return;
    payouts_[level] = each;
    if (!state_.empty()) {
        std::ofstream file(state_ + "/" + PayoutsFile, std::ios::trunc);
        for (auto &[key, credits] : payouts_) file << key << ' ' << credits << '\n';
        if (!file) throw std::runtime_error(std::string("could not write ") + PayoutsFile);
    }
}

// Lines of "<Red Star level> <credits an artifact>".
std::map<int, int> ResearchDuty::ReadPayouts(const std::string &state) {
    std::map<int, int> payouts;
    if (state.empty()) return payouts;
    std::ifstream file(state + "/" + PayoutsFile, std::ios::binary);
    if (!file) return payouts;
    std::stringstream whole;
    whole << file.rdbuf();
    std::string text = whole.str();
    // File.ReadAllLines: lines end at "\r\n", "\n" or "\r".
    std::vector<std::string> lines;
    std::string current;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '\r' || text[i] == '\n') {
            lines.push_back(current);
            current.clear();
            if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') i++;
        } else {
            current += text[i];
        }
    }
    if (!current.empty()) lines.push_back(current);
    for (const std::string &line : lines) {
        // String.Split(' ', RemoveEmptyEntries): runs of spaces only, so a tab stays inside a part.
        std::vector<std::string> parts;
        size_t at = 0;
        while (true) {
            size_t space = line.find(' ', at);
            std::string piece = line.substr(at, space == std::string::npos ? std::string::npos : space - at);
            if (!piece.empty()) parts.push_back(piece);
            if (space == std::string::npos) break;
            at = space + 1;
        }
        if (parts.size() != 2) continue;
        auto level = dotnet::ParseInt(parts[0]);
        auto credits = dotnet::ParseInt(parts[1]);
        if (level && credits && *credits > 0) payouts[*level] = *credits;
    }
    return payouts;
}

}  // namespace hades::watcher
