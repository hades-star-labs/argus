using System.Text.Json;
using FlatBuffers;
using Logic;

// The player's own record from LogicMessageFullPlayerUpdate, loaded the way the client loads it
// (LogicMessageFullPlayerUpdateHandler: LogicHumanPlayer.LoadFromFB). Written as <base>.json: level, influence,
// economy, Red Star progress, every module's research (level, blueprints, Dark and Light Quantum levels), ship design
// levels, research in progress and the linked Quantum Star. Contact details and notification settings are left out.
internal static class PlayerExport
{
    public static void TryWrite(byte[] plain, string basePath)
    {
        try
        {
            LogicMessageFullPlayerUpdate message = (LogicMessageFullPlayerUpdate)Messages.Unpack(plain);
            LogicHumanPlayer player = new LogicHumanPlayer { Id = message.m_playerId };
            player.LoadFromFB(new ByteBuffer(message.m_playerBinary));
            File.WriteAllText(basePath + ".json", JsonSerializer.Serialize(Describe(player), new JsonSerializerOptions { WriteIndented = true }));
        }
        catch (Exception error)
        {
            File.WriteAllText(basePath + ".error.txt", error.ToString());
        }
    }

    private static object Describe(LogicHumanPlayer player)
    {
        LogicDataTables tables = LogicDataTables.Instance;
        LogicTechManager tech = player.TechManager;
        LogicEconomyManager economy = player.EconomyManager;
        string ModuleName(int index) => index >= 0 && index < tables.m_lstModuleData.Count ? tables.m_lstModuleData[index].Name : $"module {index}";
        string ShipName(int index) => index >= 0 && index < tables.m_lstShipData.Count ? tables.m_lstShipData[index].Name : $"ship {index}";
        return new
        {
            level = player.XPManager.GetLevel(),
            influence = player.InfluencePoints,
            maxInfluence = player.MaxInfluenceReached,
            allianceId = player.AllianceId,
            blueStarFragments = player.BlueStarFragments,
            whiteStarSeasonWins = player.WSSeasonWins,
            access = new { whiteStars = player.HasAccessToWhiteStars, blueStars = player.HasAccessToBlueStars, quantumStars = player.HasAccessToQuantumStars },
            economy = new
            {
                credits = economy.StoredBC,
                maxCredits = economy.MaxBCStorage,
                creditsPerHour = economy.TotalBCChangePerHr,
                hydrogen = economy.StoredFuelInt,
                maxHydrogen = economy.MaxFuelStorageInt,
                hydrogenPerHour = economy.TotalFuelChangePerHr,
                planetsColonized = economy.TotalPlanetsColonized,
                maxFleetSlots = economy.MaxFleetSlots,
            },
            redStars = new { highestLevel = player.RedStarManager.MaxStarLevel, currentLevel = player.RedStarManager.CurrentStarLevel, darkRedStar = player.RedStarManager.IsDarkRS, searching = player.RedStarManager.Searching },
            modules = tech.m_moduleInfos.OrderBy(pair => ModuleName(pair.Key)).Select(pair => new
            {
                name = ModuleName(pair.Key),
                level = pair.Value.UpgradeLevelUnlocked,
                blueprints = pair.Value.BaseBlueprintsCollected,
                dark = pair.Value.DarkLevelUnlocked,
                darkBlueprints = pair.Value.DarkBlueprintsCollected,
                light = pair.Value.LightLevelUnlocked,
                lightBlueprints = pair.Value.LightBlueprintsCollected,
            }).ToList(),
            shipDesignLevels = tech.CloneUnlockedShipLevels().ToDictionary(pair => ShipName(pair.Key), pair => pair.Value),
            shipDesignUpgrade = tech.CurrentShipBeingUpgraded < 0 ? null : new
            {
                ship = ShipName(tech.CurrentShipBeingUpgraded),
                toLevel = tech.CurrentUpgradeLevelTarget,
                secondsLeft = tech.SecondsLeftForCurrentDesignUpgrade,
            },
            research = Enumerable.Range(0, 2).Select(tech.GetResearchSlotAtIndex).Where(slot => slot != null).Select(slot => new
            {
                module = slot.ModuleUnderResearch?.Name,
                mode = slot.UpgradeMode,
                secondsLeft = slot.m_secondsRemainingForUpgrade,
            }).ToList(),
            linkedQuantumStar = player.m_currentlyLinkedQuantumStar == null ? null : new
            {
                name = player.m_currentlyLinkedQuantumStar.StarName,
                sentBattleship = player.m_currentlyLinkedQuantumStar.SentBattleship,
                sentTransport = player.m_currentlyLinkedQuantumStar.SentTransport,
                sentMiner = player.m_currentlyLinkedQuantumStar.SentMiner,
            },
        };
    }
}
