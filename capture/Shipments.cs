using System.Text.Json;
using Logic;

// Every shipment's movements during one visit to the local player's home star, written as
// shipments-<star><suffix>.json by rebuild: the planets and buildings, the player's ships with their modules, the
// shipments waiting at the start, then per tick each shipment that appeared, moved (planet to ship, ship to planet,
// ship to ship) or was delivered, each ship launched, destroyed, docked or undocked, and each command with its plain
// fields. A shipment is a LogicTransportItem, held in LogicStaticObject.m_lstTradeJobs on a planet or building and
// in LogicCapitalShip.m_lstCarriedJobs on a ship; its ShipmentUID is unique within the star.
// One credits and hydrogen reading from the local player's record, on the session's clock (index.tsv seconds).
internal readonly record struct PlayerReading(double SessionSeconds, long Credits, long Hydrogen);

// The local player's record through a session: the full record (LogicMessageFullPlayerUpdate), then each partial update
// applied to it the way LogicMessagePartialPlayerUpdateHandler does, loading only the fields its UpdateFlags name.
internal sealed class PlayerRecord
{
    private LogicHumanPlayer player;
    private bool failed;

    public PlayerReading? Latest { get; private set; }

    // The record as the messages applied so far leave it, or null before the full record or after a failure.
    public LogicHumanPlayer Player => failed ? null : player;

    public PlayerReading? Apply(LogicMessage message, double sessionSeconds)
    {
        if (failed)
        {
            return null;
        }
        try
        {
            if (message is LogicMessageFullPlayerUpdate full)
            {
                player = new LogicHumanPlayer { Id = full.m_playerId };
                player.LoadFromFB(new FlatBuffers.ByteBuffer(full.m_playerBinary));
            }
            else if (message is LogicMessagePartialPlayerUpdate partial && player != null)
            {
                player.LoadFromFB(new FlatBuffers.ByteBuffer(partial.m_playerBinary), (LogicHumanPlayer.PlayerSaveFields)partial.UpdateFlags);
            }
            else
            {
                return null;
            }
        }
        catch (Exception error)
        {
            Console.WriteLine($"  player record not followed past {sessionSeconds} s: {error.GetType().Name}: {error.Message}");
            failed = true;
            return null;
        }
        Latest = new PlayerReading(sessionSeconds, player.EconomyManager.StoredBC, player.EconomyManager.StoredFuelInt);
        return Latest;
    }
}

internal sealed class ShipmentRecorder
{
    private readonly LogicSolarSystem system;
    private readonly int startSubtick;
    private readonly long owner;
    private readonly Dictionary<int, LogicSector> sectorOf = new Dictionary<int, LogicSector>();
    // Ships present now, and every ship ever seen: a drone can deliver its last shipment and vanish in the same tick.
    private readonly Dictionary<int, string> shipKinds = new Dictionary<int, string>();
    private readonly Dictionary<int, string> shipKindsEver = new Dictionary<int, string>();
    // Sectors with a Shipment Teleport running after the last tick, and those started this tick. The first shipment
    // leaves in the command's own tick, and later ones every STPeriodTicks while ShipmentTeleportShipmentsRemaining is
    // above zero (LogicSector.TickShipmentTeleport), so a one-shipment teleport starts and ends inside one tick.
    private HashSet<LogicSector> teleporting;
    private readonly HashSet<LogicSector> teleportStarted = new HashSet<LogicSector>();
    private readonly List<object> events = new List<object>();
    private readonly object staticsAtStart;
    private readonly object shipsAtStart;
    private readonly List<object> shipmentsAtStart = new List<object>();
    private Dictionary<int, (bool onShip, int holder, LogicTransportItem item)> where;
    private Dictionary<int, int> docks;
    private int waitingAtStart, appeared, byDrone, byShip, byTeleport, removed, dronesLaunched;
    private long baseValueDelivered;

    public ShipmentRecorder(LogicSolarSystem system, int startSubtick)
    {
        this.system = system;
        this.startSubtick = startSubtick;
        owner = system.OwnerPlayerId;
        foreach (LogicSector sector in system.HexGrid.Sectors.Where(sector => sector != null))
        {
            foreach (int id in sector.SortedPlanetsAndMoons.Keys) sectorOf[id] = sector;
            foreach (int id in sector.SortedBuildings.Keys) sectorOf[id] = sector;
        }
        staticsAtStart = system.SortedStaticObjects.Values.Select(DescribeStatic).ToList();
        shipsAtStart = OwnShips().Select(DescribeShip).ToList();
        foreach (LogicCapitalShip ship in system.SortedShips.Values)
        {
            shipKinds[ship.ObjectID] = ship.GetCapitalShipData().Name;
            shipKindsEver[ship.ObjectID] = ship.GetCapitalShipData().Name;
        }
        teleporting = Teleporting();
        where = Locate();
        docks = Docks();
        foreach ((int uid, (bool onShip, int holder, LogicTransportItem item)) in where)
        {
            shipmentsAtStart.Add(new { shipment = Describe(item), onShip, holder });
            waitingAtStart += onShip ? 0 : 1;
        }
    }

    // Only the owner's own home star has shipments to follow.
    public static bool Applies(LogicSolarSystem system, long localPlayerId) => system.IsYellowStar() && system.OwnerPlayerId == localPlayerId;

    private double Seconds() => Math.Round((system.CurrentSubtick - startSubtick) / (double)LogicTime.CONST_TicksPerSecond, 2);

    private IEnumerable<LogicCapitalShip> OwnShips() => system.SortedShips.Values.Where(ship => ship.OwnerPlayerId == owner);

    private object DescribeStatic(LogicStaticObject item) => new
    {
        id = item.ObjectID,
        // Moons carry no data row, so they have no name.
        kind = item.Data?.Name ?? (item is LogicMoon ? "Moon" : null),
        level = item is LogicPlanet planet ? planet.UpgradeLevel + 1 : item is LogicSpaceBuilding building ? building.UpgradeLevel + 1 : (int?)null,
        sector = sectorOf.TryGetValue(item.ObjectID, out LogicSector at) ? new[] { at.q, at.r } : null,
        owned = item.OwnerPlayerId == owner,
        shipments = item.m_lstTradeJobs.Count,
    };

    private static object DescribeShip(LogicCapitalShip ship) => new
    {
        id = ship.ObjectID,
        kind = ship.GetCapitalShipData().Name,
        level = ship.ShipUpgradeLevel + 1,
        docked = ship.DockedObjectID,
        modules = ship.ModuleSlots?.Where(slot => slot.Module != null).Select(slot => new { name = slot.Module.m_data.Name, level = slot.Module.ZeroBasedUpgradeLevel + 1 }).ToList(),
        carrying = ship.m_lstCarriedJobs.Count,
        droneBonusPercent = ship.m_shipmentDroneTotalBonusFromShipmentComputerAndDelivery,
    };

    private static object Describe(LogicTransportItem item) => new
    {
        uid = item.ShipmentUID,
        resource = item.ShipmentResourceType,
        reward = item.ShipmentReward,
        destination = item.ShipmentDestinationObjectId,
        slots = item.ShipmentSlots,
        relic = item.IsArtifactOrRelic(),
    };

    private Dictionary<int, (bool, int, LogicTransportItem)> Locate()
    {
        Dictionary<int, (bool, int, LogicTransportItem)> found = new Dictionary<int, (bool, int, LogicTransportItem)>();
        foreach (LogicStaticObject item in system.SortedStaticObjects.Values)
        {
            foreach (LogicTransportItem shipment in item.m_lstTradeJobs) found[shipment.ShipmentUID] = (false, item.ObjectID, shipment);
        }
        foreach (LogicCapitalShip ship in system.SortedShips.Values)
        {
            foreach (LogicTransportItem shipment in ship.m_lstCarriedJobs) found[shipment.ShipmentUID] = (true, ship.ObjectID, shipment);
        }
        return found;
    }

    private HashSet<LogicSector> Teleporting() => sectorOf.Values.Where(sector => sector.ShipmentTeleportShipmentsRemaining > 0).ToHashSet();

    private Dictionary<int, int> Docks() => OwnShips().ToDictionary(ship => ship.ObjectID, ship => ship.DockedObjectID);

    // Called for each command at its tick, before the tick runs it.
    public void Command(LogicCommand command, bool valid)
    {
        Dictionary<string, object> fields = Timeline.Fields(command);
        events.Add(new { t = Seconds(), e = "command", command = command.GetType().Name, ran = valid, fields });
        if (valid && command is LogicCommandActivateShipmentTeleport && system.HexGrid.GetSector((int)fields["m_sectorQ"], (int)fields["m_sectorR"]) is LogicSector sector)
        {
            teleportStarted.Add(sector);
        }
    }

    // Called after each tick.
    public void Sample()
    {
        double t = Seconds();
        HashSet<int> alive = new HashSet<int>();
        foreach (LogicCapitalShip ship in system.SortedShips.Values)
        {
            alive.Add(ship.ObjectID);
            shipKindsEver.TryAdd(ship.ObjectID, ship.GetCapitalShipData().Name);
            if (shipKinds.TryAdd(ship.ObjectID, ship.GetCapitalShipData().Name) && ship.OwnerPlayerId == owner)
            {
                events.Add(new { t, e = "ship-launched", ship = DescribeShip(ship) });
                dronesLaunched += ship.GetCapitalShipData().Name == "ShipmentDrone" ? 1 : 0;
            }
        }
        foreach (int id in shipKinds.Keys.Where(id => !alive.Contains(id)).ToList())
        {
            if (docks.ContainsKey(id)) events.Add(new { t, e = "ship-gone", ship = id, kind = shipKinds[id], docked = docks[id] });
            shipKinds.Remove(id);
        }
        Dictionary<int, int> nowDocks = Docks();
        foreach ((int id, int dock) in nowDocks)
        {
            if (!docks.TryGetValue(id, out int before) || before == dock) continue;
            events.Add(new { t, e = dock == -1 ? "undock" : "dock", ship = id, kind = shipKinds[id], at = dock == -1 ? before : dock });
        }
        Dictionary<int, (bool onShip, int holder, LogicTransportItem item)> now = Locate();
        foreach ((int uid, (bool onShip, int holder, LogicTransportItem item)) in now)
        {
            if (!where.TryGetValue(uid, out var before))
            {
                appeared++;
                events.Add(new { t, e = "shipment-new", shipment = Describe(item), onShip, holder });
            }
            else if (before.onShip != onShip || before.holder != holder)
            {
                events.Add(new { t, e = "shipment-moved", shipment = Describe(item), from = new { onShip = before.onShip, holder = before.holder }, to = new { onShip, holder } });
            }
            else if (before.item.ShipmentReward != item.ShipmentReward)
            {
                events.Add(new { t, e = "shipment-reward", shipment = Describe(item), was = before.item.ShipmentReward });
            }
        }
        foreach ((int uid, (bool onShip, int holder, LogicTransportItem item)) in where.Where(pair => !now.ContainsKey(pair.Key)))
        {
            // A drone or transport delivers when it reaches the destination; a shipment leaving a planet or building
            // in a sector with a Shipment Teleport running was teleported. Anything else is counted as removed.
            string how = onShip ? (shipKindsEver.GetValueOrDefault(holder) == "ShipmentDrone" ? "drone" : "ship")
                : sectorOf.TryGetValue(holder, out LogicSector sector) && (teleporting.Contains(sector) || teleportStarted.Contains(sector)) ? "teleport" : "removed";
            switch (how)
            {
                case "drone": byDrone++; break;
                case "ship": byShip++; break;
                case "teleport": byTeleport++; break;
                default: removed++; break;
            }
            if (how != "removed") baseValueDelivered += item.ShipmentReward;
            events.Add(new { t, e = "shipment-gone", how, shipment = Describe(item), onShip, holder });
        }
        where = now;
        docks = nowDocks;
        teleporting = Teleporting();
        teleportStarted.Clear();
    }

    public void Write(string path, long starId, double arrivalSessionSeconds, List<PlayerReading> readings)
    {
        PlayerReading? first = readings.Count == 0 ? null : readings.LastOrDefault(r => r.SessionSeconds <= arrivalSessionSeconds, readings[0]);
        PlayerReading? last = readings.Count == 0 ? null : readings[^1];
        object result = new
        {
            star = starId,
            seconds = Seconds(),
            arrivalSessionSeconds,
            summary = Summary(first, last),
            statics = staticsAtStart,
            ships = shipsAtStart,
            shipmentsAtStart,
            events,
            staticsAtEnd = system.SortedStaticObjects.Values.Select(DescribeStatic).ToList(),
            shipsAtEnd = OwnShips().Select(DescribeShip).ToList(),
            playerRecord = readings.Select(r => new { sessionSeconds = r.SessionSeconds, credits = r.Credits, hydrogen = r.Hydrogen }).ToList(),
        };
        File.WriteAllText(path, JsonSerializer.Serialize(result));
        Console.WriteLine($"shipments: {waitingAtStart} waiting at the start, {appeared} appeared, {byDrone + byShip + byTeleport} delivered "
            + $"({byDrone} by drone, {byShip} by ship, {byTeleport} teleported), {removed} removed otherwise, {Waiting()} left; "
            + $"base value delivered {baseValueDelivered}; {dronesLaunched} drones launched"
            + (first is PlayerReading a && last is PlayerReading b ? $"; credits {a.Credits} to {b.Credits} and hydrogen {a.Hydrogen} to {b.Hydrogen} by the player record" : "")
            + $"; written to {Path.GetFileName(path)}");
    }

    private int Waiting() => system.SortedStaticObjects.Values.Sum(item => item.m_lstTradeJobs.Count);

    private object Summary(PlayerReading? first, PlayerReading? last) => new
    {
        waitingAtStart,
        appeared,
        deliveredByDrone = byDrone,
        deliveredByShip = byShip,
        teleported = byTeleport,
        removedOtherwise = removed,
        leftAtEnd = Waiting(),
        baseValueDelivered,
        dronesLaunched,
        // From the player record: drone launches, lane links and teleports are paid from the account, which the star's
        // own CurrentOwnerPlayerHydrogenAmount (the figure mining checks storage against) never sees.
        creditsAtStart = first?.Credits,
        creditsAtEnd = last?.Credits,
        hydrogenAtStart = first?.Hydrogen,
        hydrogenAtEnd = last?.Hydrogen,
    };
}
