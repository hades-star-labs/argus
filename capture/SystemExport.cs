using System.Reflection;
using System.Text.Json;
using FlatBuffers;
using Logic;

// A star system received in LogicMessageSolarSystemData, loaded the way the client loads it
// (LogicMessageSolarSystemDataHandler: Compression.Decompress, then LogicSolarSystem.LoadFromFB). Written next to the
// message as <base>.fb (the decompressed save data, for decoding again later) and <base>.json: every sector with its
// planets and moons, buildings, ships with their fitted modules, Cerberus bases (data row, level, HP, the player a
// Quantum base is assigned to, its server-made weapons) and Cerberus wave (the ships of each stage). Planet and building
// levels are the game's zero-based upgrade level plus one, as the game shows them.
internal static class SystemExport
{
    public static void TryWrite(byte[] plain, string basePath)
    {
        try
        {
            LogicMessageSolarSystemData message = (LogicMessageSolarSystemData)Messages.Unpack(plain);
            Compression.Decompress(message.m_solarSystemBinaryCompressed, out byte[] saved);
            File.WriteAllBytes(basePath + ".fb", saved);
            File.WriteAllText(basePath + ".json", JsonSerializer.Serialize(Describe(message.m_solarSystemId, saved), new JsonSerializerOptions { WriteIndented = true }));
        }
        catch (Exception error)
        {
            File.WriteAllText(basePath + ".error.txt", error.ToString());
        }
    }

    public static object Describe(long systemId, byte[] saved)
    {
        LogicSolarSystem system = new LogicSolarSystem(systemId);
        system.LoadFromFB(new ByteBuffer(saved));
        LogicQuantumStarInstanceData quantum = system.QuantumStar;
        return new
        {
            id = systemId,
            starType = system.CustomStarType,
            level = system.SolarSystemGenLevel,
            darkRedStar = system.IsDarkRedStar,
            edge = system.HexGrid?.EdgeSize,
            // The server's spawn schedule as the star holds it, in seconds of the star's own clock (CurrentActualTick):
            // Destroyers launched from the star, and "random map spawns" sent to a sector picked by GhostsSpawnWeight.
            clockSeconds = system.CurrentActualTick / LogicTime.CONST_TicksPerSecond,
            redStar = system.RedStarStats == null ? null : new
            {
                destroyerSeconds = (typeof(LogicRedStarMissionStats).GetField("m_destroyerSpawnTicks", BindingFlags.Instance | BindingFlags.NonPublic)
                    ?.GetValue(system.RedStarStats) as int[])?.Select(tick => tick / LogicTime.CONST_TicksPerSecond).ToList(),
                destroyersSpawned = typeof(LogicRedStarMissionStats).GetField("m_numDestroyersSpawnedSoFar", BindingFlags.Instance | BindingFlags.NonPublic)
                    ?.GetValue(system.RedStarStats),
                randomMapSpawns = system.RedStarStats.m_lstRandomMapSpawns?.Select(Spawn).ToList(),
            },
            quantum = quantum == null ? null : new
            {
                starLevel = quantum.StarLevel,
                allianceId = quantum.AllianceID,
                gates = quantum.CachedGatesByOwnerPlayerID?.Values.Select(gate => Player(gate.Member)).ToList(),
            },
            sectors = system.HexGrid?.Sectors.Where(sector => sector != null).Select(sector => new
            {
                q = sector.q,
                r = sector.r,
                index = sector.SectorDataIndex,
                planetLevel = PlanetLevel(sector),
                planets = sector.SortedPlanetsAndMoons.Values.Select(body => new
                {
                    name = body.Data?.Name,
                    level = (body as LogicPlanet)?.UpgradeLevel + 1,
                    owner = body.OwnerPlayerId,
                }).ToList(),
                buildings = sector.SortedBuildings.Values.Select(building => new
                {
                    name = building.Data?.Name,
                    level = building.UpgradeLevel + 1,
                    owner = building.OwnerPlayerId,
                }).ToList(),
                ships = sector.SortedShips.Values.Select(ship => new
                {
                    name = ship.GetCapitalShipData().Name,
                    owner = ship.OwnerPlayerId,
                    level = ship.ShipUpgradeLevel + 1,
                    hp = ship.CurrentHP,
                    maxHp = ship.MaxHP,
                    modules = ship.ModuleSlots?.Where(slot => slot.Module != null).Select(slot => new
                    {
                        name = slot.Module.m_data.Name,
                        level = slot.Module.ZeroBasedUpgradeLevel + 1,
                        dark = slot.Module.DarkUpgradeLevel,
                        light = slot.Module.LightUpgradeLevel,
                    }).ToList(),
                }).ToList(),
                bases = sector.SortedCerberusStations.Values.Select(station => new
                {
                    name = station.Data?.Name,
                    level = (station.Data as LogicCerberusStationData)?.DisplayLevel,
                    hp = station.m_hp,
                    shield = station.m_shield,
                    maxHp = (station.Data as LogicCerberusStationData)?.MaxHP,
                    maxShield = (station.Data as LogicCerberusStationData)?.MaxShield,
                    vulnerableTo = Player(station.VulnerableToPlayer),
                    weapons = station.m_lstCustomWeaponModules?.Select(module => new { name = module.m_data.Name, level = module.ZeroBasedUpgradeLevel + 1 }).ToList(),
                }).ToList(),
                scheduledSpawns = sector.m_lstScheduledSpawns?.Select(Spawn).ToList(),
                wave = sector.Wave == null ? null : new
                {
                    id = sector.Wave.WaveID,
                    resetSeconds = sector.Wave.ResetPeriodTicks / LogicTime.CONST_TicksPerSecond,
                    stages = sector.Wave.ShipsToSpawnPerStage?.Select(stage => stage.Select(index => LogicDataTables.Instance.m_lstShipData[index].Name).ToList()).ToList(),
                    storms = sector.Wave.StormsToSpawnPerStage,
                },
            }).Where(sector => sector.ships.Count > 0 || sector.bases.Count > 0 || sector.wave != null || sector.planets.Count > 0 || sector.buildings.Count > 0 || sector.scheduledSpawns != null).ToList(),
        };
    }

    private static object Spawn(LogicDynamicSpawnInfo spawn) => new
    {
        seconds = spawn.m_tickToSpawn / LogicTime.CONST_TicksPerSecond,
        ships = spawn.m_shipsToSpawn.Select(index => LogicDataTables.Instance.m_lstShipData[index].Name).ToList(),
        fromCentre = spawn.m_distanceFromSectorCenter,
        spread = new[] { spawn.m_minRange, spawn.m_maxRange },
        // LogicShipSpawner takes this in seconds: the warning shows that long before the ships arrive.
        delaySeconds = spawn.m_spawnDelay,
    };

    private static object Player(LogicPlayerInfo player) => player == null ? null : new
    {
        id = player.PlayerID,
        name = player.PlayerName,
        allianceId = player.AllianceID,
        xp = player.PlayerXP,
        influence = player.InfluencePoints,
    };

    // A sector's first planet can be a moon, which has no Red Star level.
    private static int PlanetLevel(LogicSector sector)
    {
        try
        {
            return sector.GetSectorRSPlanetLevel();
        }
        catch (Exception)
        {
            return -1;
        }
    }
}
