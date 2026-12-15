// Collecting finished research, shared by the mining job and the scan job, which step it from their own loops
// (ResearchDuty in watcher/ResearchDuty.cs). Once finished research shows at the account's research station, it waits a
// pause (BeforeOrder) and collects what the account's credit storage has room for: every slot ready at once
// (LogicCommandClaimResearchedArtifactRewards for slot -1, the research screen's collect button) when all of it fits,
// otherwise one slot, and none while even one would take the stored credits over the storage. Research held so keeps
// its slot and is collected once there is room. After a collection it checks the collected slots left the station
// within LeftWait and waits for the payment to show before collecting again.
//
// A transport docked at the station hands over the artifacts it carries whenever a slot is free, so collecting is what
// frees a transport loaded with artifacts for shipments. For the same reason it collects nothing while a transport
// carrying the strategic artifact is docked there: the freed slot would take it.
//
// The server pays the credits, and the game adds no more than the storage holds, so credits over it are lost. The
// payout is in none of the client's data, so the duty measures each collection: the first change in stored credits
// after it, per artifact, kept for the artifacts' Red Star level in the state folder (PayoutsFile) when they share one
// and the storage did not fill.
#pragma once

#include "game.hpp"
#include "utc.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>

namespace hades::watcher {

class ResearchDuty {
public:
    static constexpr const char *PayoutsFile = "research-payouts";
    // Credits one Red Star 6 artifact paid the watching account on collection (16 November 2026), used for a level
    // with no payout measured, when no level has one.
    static constexpr int DefaultPayout = 7200;

    using Send = std::function<bool(game::Object *command)>;

    // state: the folder PayoutsFile is kept in, or empty to keep measured payouts for this run only.
    ResearchDuty(Send send, bool dryRun, std::string state = "");

    // Finished research the storage has room for waits at the station, or a collection sent has not shown yet, or
    // its payment has not; never on a dry run, and not for research held for want of room.
    bool Pending() const { return pending_; }
    // The estimated payment of a collection whose credits have not shown yet.
    int CreditsOnTheWay() const { return creditsOnTheWay_; }
    // What one artifact of the Red Star level pays: as measured for that level, else the most measured for any, else
    // DefaultPayout.
    int Payout(int level) const;

    // creditsComing: credits another duty has on the way, such as a shipment run being flown.
    void Step(game::Object *system, game::Object *player, utc::Ticks now, int creditsComing = 0);

private:
    void WatchPayment(game::Object *economy, utc::Ticks now);
    static std::map<int, int> ReadPayouts(const std::string &state);

    Send send_;
    bool dryRun_;
    std::string state_;
    std::map<int, int> payouts_;
    std::optional<utc::Ticks> collectAt_;
    // The research component of the last collection, until its slots are seen to leave.
    game::Handle collected_;
    int readyAfter_ = 0;
    utc::Ticks leftBy_{};
    bool paying_ = false;
    int creditsBefore_ = 0;
    int paidCount_ = 0;
    std::optional<int> paidLevel_;
    utc::Ticks payoutBy_{};
    int heldCount_ = 0;
    bool dryRunNoted_ = false;
    bool strategicNoted_ = false;
    bool pending_ = false;
    int creditsOnTheWay_ = 0;
};

}  // namespace hades::watcher
