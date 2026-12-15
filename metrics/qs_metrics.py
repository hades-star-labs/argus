"""Quantum Star metrics (hades_qs_*), from the watcher service's Quantum Star watch (watcher-cpp qs_watch.cpp).

The watch writes, under the watcher's recordings folder:
- live/qs.json every minute while it is in the star: {updated (Unix ms), session, flare, state}, state being qs_view's
  document (timers, counters, gates, icePlanet, players, bases, cerberus, log);
- qs/flare-<yyyymmdd-hh>.json for each flare-up it watches: {flare, updated, end, first, log, events, damage, last}.
  log is the star's log kept whole past the game's 400 entries; events the kills, losses, jumps and refreshes it saw
  (Unix s); damage the hit points per player id, {toCerberus, toBases, received}; last the latest document.
  Flare-ups from before the watch (tooling/dev/qs_flares.py) carry source and missing, naming what they lack.

flare_metrics gives a flare-up's totals per player, up to a moment (for the backfill) or all of it (for the
exporter); live_metrics the star now. Every series carries flare (the file's key) and, per player, player (the name)
and player_id.
"""

import time

# The live file counts as current for this long after its last write; the watch writes it every minute.
LIVE_FRESH_SECONDS = 180
TICKS_PER_SECOND = 20
# The game's log timestamps are seconds since 2000-01-01Z.
GAME_EPOCH = 946684800
# A file still counts as the flare-up under way until this long after its end.
CURRENT_AFTER_END = 3600

LOG_COUNTS = {
    "QS_CerbBaseDestroyed": ("hades_qs_bases_destroyed_total", "Quantum Bases destroyed, by the player the base was set against"),
    "QS_IcePlanetArtifactBoosted": ("hades_qs_ice_boosts_total", "Artifacts boosted on the Ice Planet"),
    "QS_ArtifactDroppedOnOtherPlayer": ("hades_qs_artifacts_dropped_total", "Artifacts dropped on another player's gate"),
    "QS_ArtifactPickedUpFromOtherPlayer": ("hades_qs_artifacts_picked_up_total", "Artifacts picked up from another player's gate"),
}


def player_label(player):
    """The labels of a {id, name} player."""
    return {"player": player.get("name") or f"player {player.get('id')}", "player_id": str(player.get("id") or "")}


def members(flare):
    """Every player the flare-up's file names, by id (or name when it has no id): gates, bases, log and events."""
    found = {}

    def take(player):
        if isinstance(player, dict) and (player.get("id") or player.get("name")):
            found[player.get("id") or player.get("name")] = player

    last = flare.get("last") or {}
    for gate in last.get("gates") or []:
        take(gate.get("player"))
    for base in last.get("bases") or []:
        take(base.get("vulnerableTo"))
    for entry in flare.get("log") or []:
        take(entry.get("player"))
    for event in flare.get("events") or []:
        take(event.get("owner"))
        take(event.get("by"))
    return found


def flare_metrics(out, flare, upto=None):
    """A flare-up's totals per player up to upto (Unix s), or all of it, into out (exporter.Metrics)."""
    key = flare["flare"]
    out.add("hades_qs_flare_info", 1, "1 for each flare-up recorded; source names an older recording", flare=key,
            source=flare.get("source", "watch"), missing=", ".join(flare.get("missing", [])))
    if flare.get("first") and flare.get("end"):
        out.add("hades_qs_flare_start_seconds", flare["end"] - 86400, "When the flare-up began (Unix s)", flare=key)
        out.add("hades_qs_flare_end_seconds", flare["end"], "When the flare-up ended, or ends (Unix s)", flare=key)
    names = members(flare)
    whole = upto is None

    counts = {}

    def bump(name, player, amount=1, **labels):
        if not isinstance(player, dict):
            return
        index = (name, tuple(sorted({**player_label(player), **labels}.items())))
        counts[index] = counts.get(index, 0) + amount

    fire = {}
    for entry in flare.get("log") or []:
        if not whole and entry["time"] + GAME_EPOCH > upto:
            continue
        kind = entry["type"]
        player = entry.get("player")
        if kind in LOG_COUNTS:
            bump(LOG_COUNTS[kind][0], player)
        elif kind == "QS_FirePlanetShipmentLoaded":
            # The credits are in the entry's ObjectID.
            bump("hades_qs_fire_credits", player, entry["object"])
            if isinstance(player, dict):
                fire[player.get("id") or player.get("name")] = True
        elif kind == "QS_FlareupRushed":
            bump("hades_qs_rush_hours_total", player, entry["object"])
    for event in flare.get("events") or []:
        if not whole and event["time"] > upto:
            continue
        kind = event["kind"]
        if kind == "kill":
            bump("hades_qs_kills_total", event.get("by"), ship=event["ship"])
        elif kind == "loss":
            bump("hades_qs_losses_total", event.get("owner"), ship=event["ship"])
        elif kind in ("jump", "refresh"):
            bump("hades_qs_jumps_total", event.get("owner"), ship=event["ship"], kind=kind)
            if event.get("cost") is not None:
                bump("hades_qs_jump_hydrogen_total", event.get("owner"), event["cost"])

    helps = {name: text for name, text in LOG_COUNTS.values()}
    helps.update({
        "hades_qs_fire_credits": "Credits from the Fire Planet's shipment (the Credit Planet)",
        "hades_qs_rush_hours_total": "Hours the player rushed the flare-up",
        "hades_qs_kills_total": "Cerberus ships destroyed, credited to the player who damaged them last, by ship type",
        "hades_qs_losses_total": "The player's Transports, Miners and Battleships destroyed (not drones), by ship type",
        "hades_qs_jumps_total": "Ships jumped into the star (kind jump) or jumped again after a loss (kind refresh), by ship type",
        "hades_qs_jump_hydrogen_total": "Hydrogen the jumps cost, at the player's own Red Star level (GetCorpStarJumpCostForShip)",
    })
    for (name, labels), value in sorted(counts.items()):
        out.add(name, value, helps[name], "gauge", flare=key, **dict(labels))
    # Whether each player collected the Fire Planet's credits, once anyone has: the planet pays only after the
    # corporation reaches its threshold, so before that nobody is behind.
    if fire:
        for ident, player in sorted(names.items(), key=lambda item: str(item[0])):
            out.add("hades_qs_fire_collected", 1 if ident in fire else 0,
                    "1 once the player has loaded the Fire Planet's credit shipment this flare-up", flare=key, **player_label(player))
    if whole or upto >= flare.get("updated", 0) / 1000:
        for ident, tally in sorted((flare.get("damage") or {}).items()):
            player = names.get(int(ident)) if ident.isdigit() else names.get(ident)
            labels = player_label(player or {"id": ident})
            # A kind the recording could not count is left out, not 0.
            for kind in (kind for kind in ("toCerberus", "toBases", "received") if kind in tally):
                out.add("hades_qs_damage_total", tally.get(kind, 0),
                        "Hit points dealt to Cerberus ships and bases, and taken from Cerberus, while the watch counted",
                        flare=key, kind=kind, **labels)
        last = flare.get("last") or {}
        for base in last.get("bases") or []:
            if isinstance(base.get("vulnerableTo"), dict):
                alive = 1 if (base.get("hp") or 0) > 0 or (base.get("shield") or 0) > 0 else 0
                out.add("hades_qs_base_alive", alive, "1 while the player's Quantum Base stands", flare=key,
                        base=base.get("name", ""), **player_label(base["vulnerableTo"]))
        ice = last.get("icePlanet")
        if ice:
            out.add("hades_qs_ice_slots", ice["max"], "Ice Planet boosts: all, and used", flare=key, kind="max")
            out.add("hades_qs_ice_slots", ice["boosted"], "Ice Planet boosts: all, and used", flare=key, kind="used")


def is_current(flare, now):
    return flare.get("end", 0) + CURRENT_AFTER_END > now


def live_metrics(out, live, now=None):
    """The star as the watch last saw it, while live/qs.json is fresh."""
    now = time.time() if now is None else now
    age = now - live["updated"] / 1000 if live else None
    fresh = age is not None and age < LIVE_FRESH_SECONDS
    out.add("hades_qs_live", 1 if fresh else 0, "1 while the watch is in the Quantum Star and its live file is fresh")
    if not fresh:
        return
    state = live["state"]
    timers = state["timers"]
    written = live["updated"] / 1000
    if timers["ticksToConceal"] > 0:
        out.add("hades_qs_flare_ends_at", round(written + timers["ticksToConceal"] / TICKS_PER_SECOND), "When the flare-up under way ends (Unix s)")
    else:
        out.add("hades_qs_flare_starts_at", round(written + timers["ticksToReveal"] / TICKS_PER_SECOND), "When the next flare-up starts (Unix s)")
    out.add("hades_qs_flare_active", 1 if timers["ticksToConceal"] > 0 else 0, "1 while a flare-up is under way")
    out.add("hades_qs_hours_rushed", timers["hoursRushed"], "Hours the coming flare-up has been rushed")
    counters = state["counters"]
    out.add("hades_qs_bases_destroyed_lifetime", counters["basesDestroyed"], "Quantum Bases the corporation has destroyed in this star")
    out.add("hades_qs_shipments_collected", counters["shipmentsCollected"], "Shipments collected in the last flare-up")
    out.add("hades_qs_shipment_multiplier", counters["shipmentMultiplierFP"] / 1000000, "The star's shipment value multiplier")
    out.add("hades_qs_hydro_total", counters["lastTotalHydro"], "Hydrogen the last flare-up offered")
    out.add("hades_qs_hydro_collected", counters["lastCollectedHydro"], "Hydrogen collected in the last flare-up")
    out.add("hades_qs_players_present", len(state.get("players") or []), "Players in the star now")
    for ship, count in sorted((state.get("cerberus") or {}).items()):
        out.add("hades_qs_cerberus_alive", count, "Cerberus ships in the star now, by type", ship=ship)
    bases = state.get("bases") or []
    out.add("hades_qs_bases_remaining", sum(1 for base in bases if (base.get("hp") or 0) > 0 or (base.get("shield") or 0) > 0),
            "Quantum Bases standing now")
    for gate in state.get("gates") or []:
        player = gate.get("player")
        storage = gate.get("storage")
        if not isinstance(player, dict) or not storage:
            continue
        labels = player_label(player)
        out.add("hades_qs_gate_capacity", storage["max"], "Artifacts a player's link gate holds at most", **labels)
        # Ice Planet: HasEverBeenQuantumBoosted (the planet's LogicArtifact2xBoostComponent). HasEverBeenAppliedArtifactBoost
        # is not the Ice Planet: it is a Transport's Artifact Boost module in a Red Star, so it is not counted here.
        tally = {"ice": 0, "quantum": 0, "plain": 0}
        for artifact in storage["artifacts"]:
            state_name = "ice" if artifact.get("quantumBoosted") else "quantum" if artifact.get("quantum") else "plain"
            tally[state_name] += 1
        for state_name, count in tally.items():
            out.add("hades_qs_gate_artifacts", count, "Artifacts on a player's link gate: ice (boosted on the Ice Planet), quantum, plain",
                    state=state_name, **labels)
    ice = state.get("icePlanet")
    if ice:
        out.add("hades_qs_ice_slots_now", ice["boosted"], "Ice Planet boosts used now, of hades_qs_ice_slots_max")
        out.add("hades_qs_ice_slots_max", ice["max"], "Ice Planet boosts in all")
