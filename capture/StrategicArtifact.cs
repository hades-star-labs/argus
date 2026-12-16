using Logic;

// The strategic artifact: a Red Star level 1 artifact kept for good aboard one of the home account's
// transports, to be parked on a planet when the scan counter should roll less: a
// planet holding an artifact, or with a moon holding one, makes no shipments, and its shipment timer then skips its roll
// (LogicShipmentGenerationComponent.GenerateShipments returns before CreateNewRandom). It is never researched. A
// transport docked at the account's research station hands every artifact it carries to a free research slot, on arrival
// and on every tick after (LogicCapitalShip.DeliverArtifacts), so the pilot never takes the artifact, or a transport
// carrying it, to the station, and collects no research while a transport carrying it is docked there, since collecting
// frees a slot. Every level 1 artifact counts.
internal static class StrategicArtifact
{
    // Where it is: aboard one of the player's ships, parked on one of the player's holders of shipments (a planet or
    // moon), or in a slot of the player's research station, which researches it in its turn; all null when it is in none.
    public sealed record Place(LogicCapitalShip Ship, LogicStaticObject Holder, LogicSpaceBuilding Station = null)
    {
        public bool Missing => Ship == null && Holder == null && Station == null;
    }

    public static bool Is(LogicTransportItem item) => item != null && item.IsArtifactButNotRelic() && item.Artifact.ModuleRSLevel_ZeroBased == 0;

    public static bool Aboard(LogicCapitalShip ship) => ship != null && ship.m_lstCarriedJobs.Any(Is);

    public static Place Find(LogicSolarSystem system, long playerId)
    {
        LogicCapitalShip ship = system.SortedShips.Values.FirstOrDefault(candidate => candidate.OwnerPlayerId == playerId && Aboard(candidate));
        LogicStaticObject holder = ship != null ? null : system.SortedStaticObjects.Values
            .FirstOrDefault(candidate => candidate.OwnerPlayerId == playerId && candidate.m_lstTradeJobs != null && candidate.m_lstTradeJobs.Any(Is));
        LogicSpaceBuilding station = ship != null || holder != null ? null : system.SortedStaticObjects.Values.OfType<LogicSpaceBuilding>()
            .FirstOrDefault(building => building.OwnerPlayerId == playerId
                && building.GetLogicComponent<LogicResearchComponent>()?.m_lstResearchItems.Any(item => Is(item.Artifact)) == true);
        return new Place(ship, holder, station);
    }

    // The ship is docked at the player's own research station, where a free slot would take the artifact.
    public static bool AtResearchStation(LogicSolarSystem system, LogicCapitalShip ship) =>
        ship != null && system.GetStaticObjectByObjectId(ship.DockedObjectID) is LogicSpaceBuilding building && building.OwnerPlayerId == ship.OwnerPlayerId
        && building.Data == LogicDataTables.Instance.GetResearchStation();
}
