using System.Reflection;
using FlatBuffers;
using Logic;
using Logic.Utils;

// A player's home star as the harness (harness/HomeScan.cs) and the rebuild read it: its hex
// numbers, its random counter, its scans in progress, what a scanned sector became, and a copy of it to try things on.
//
// Hex numbers follow the home star map: ring 1 is 1 to 6, ring 2 is 7 to 18 and ring 3 is 19 to 36, each counted
// clockwise from the hex straight above the star, with the hexes where LogicSector.GetCenterPosition places them (world
// y up, as the client draws the map). A home star holds every hex within 3 of the star (solar_system_gen_data "Home",
// HexGridMaxRadius 3).
//
// The random counter (LogicSolarSystem.m_planetGenerationSeed) goes up by one at every CreateNewRandom, and the draw that
// follows is seeded with it. A scan draws once when it finishes (LogicSector.ExpandYellowStarSectorWithLowestAvailableSectorData),
// so what a sector becomes, and where its planets, asteroids and Cerberus land, depends only on the counter then.
internal static class HomeStar
{
    private static readonly FieldInfo RandomCounter = typeof(LogicSolarSystem).GetField("m_planetGenerationSeed", BindingFlags.Instance | BindingFlags.NonPublic)
        ?? throw new MissingFieldException("LogicSolarSystem.m_planetGenerationSeed");
    private static readonly MethodInfo GetSectorsInUse = typeof(LogicHexGridMap).GetMethod("GetSectorsInUse", BindingFlags.Instance | BindingFlags.NonPublic)
        ?? throw new MissingMethodException("LogicHexGridMap.GetSectorsInUse");

    // The sector table rows the star's revealed sectors use, which a reveal's draw passes over
    // (LogicSector.ExpandYellowStarSectorWithLowestAvailableSectorData).
    public static HashSet<int> SectorsInUse(LogicSolarSystem system) => (HashSet<int>)GetSectorsInUse.Invoke(system.HexGrid, null);

    private static readonly List<(int Q, int R)> s_numbered = NumberedCells();

    // 0 for a hex outside a home star.
    public static int Number(int q, int r) => s_numbered.IndexOf((q, r)) + 1;

    public static (int Q, int R)? Cell(int number) => number >= 1 && number <= s_numbered.Count ? s_numbered[number - 1] : null;

    public static int Counter(LogicSolarSystem system) => (int)RandomCounter.GetValue(system);

    public static List<LogicSpaceBuilding> ScannersScanning(LogicSolarSystem system) => system.HexGrid.Sectors
        .Where(sector => sector != null)
        .SelectMany(sector => sector.SortedBuildings.Values)
        .Where(building => building.GetLogicComponent<LogicSectorScannerComponent>()?.m_ticksRemainingForScout >= 0)
        .ToList();

    public static string SectorType(LogicSector sector)
    {
        if (sector.SectorDataIndex < 0)
        {
            return "unexplored";
        }
        LogicYellowStarSectorData data = LogicDataTables.Instance.m_lstYellowStarSectors[sector.SectorDataIndex];
        string planets = data.PlanetTypes == null || data.PlanetTypes.Length == 0 ? "no planet" : string.Join(" and ", data.PlanetTypes);
        return $"{data.Name}, {planets}{(data.NumBases > 0 ? $", {data.NumBases} Cerberus base" : "")}{(data.BSAnomaly ? ", Blue Star anomaly" : "")}";
    }

    public static IEnumerable<LogicPlanet> Planets(LogicSolarSystem system, int q, int r) =>
        system.HexGrid.GetSector(q, r).SortedPlanetsAndMoons.Values.OfType<LogicPlanet>();

    // The point a planet in hex (q, r) is steered toward: the centre of one other hex; the corner the hex shares with two
    // others, where three hexes that all touch meet, at the average of their centres (null when they do not all touch);
    // or, for three hexes or more, the average of their centres, such as the middle of a planned cluster of planets.
    public static LogicVector2? Toward(LogicSolarSystem system, int q, int r, IReadOnlyList<(int Q, int R)> hexes)
    {
        LogicVector2 Centre((int Q, int R) cell) => system.HexGrid.GetSector(cell.Q, cell.R).GetCenterPosition(system.HexGrid);
        if (hexes.Count == 1)
        {
            return Centre(hexes[0]);
        }
        if (hexes.Count >= 3)
        {
            long x = 0, y = 0;
            foreach ((int Q, int R) cell in hexes)
            {
                x += Centre(cell).x;
                y += Centre(cell).y;
            }
            return new LogicVector2((int)(x / hexes.Count), (int)(y / hexes.Count));
        }
        bool Touch((int Q, int R) a, (int Q, int R) b) => Ring(a.Q - b.Q, a.R - b.R) == 1;
        if (hexes.Count != 2 || !Touch(hexes[0], hexes[1]) || !Touch(hexes[0], (q, r)) || !Touch(hexes[1], (q, r)))
        {
            return null;
        }
        LogicVector2 sum = Centre((q, r)) + Centre(hexes[0]) + Centre(hexes[1]);
        return new LogicVector2(sum.x / 3, sum.y / 3);
    }

    // The position of the star's first planet of a type, such as the starting desert_lv1, or null when it has none.
    public static LogicVector2? PlanetPosition(LogicSolarSystem system, string planetType) => system.SortedStaticObjects.Values
        .OfType<LogicPlanet>()
        .FirstOrDefault(planet => planet.getPlanetData().Name == planetType)?.GetPosition();

    // The Blue Star anomaly's position when it is in hex (q, r) (LogicSector.SpawnBSAnomaly places it when its sector is
    // revealed), or null.
    public static LogicVector2? AnomalyIn(LogicSolarSystem system, int q, int r)
    {
        if (system.BSAnomaly == null)
        {
            return null;
        }
        LogicSector at = system.HexGrid.GetClosestCell(system.BSAnomaly.GetPosition());
        return at.q == q && at.r == r ? system.BSAnomaly.GetPosition() : null;
    }

    // The position of a Cerberus base (LogicCerberusStation) in hex (q, r), or null.
    public static LogicVector2? BaseIn(LogicSolarSystem system, int q, int r) => system.SortedStaticObjects.Values
        .OfType<LogicCerberusStation>()
        .Select(station => station.GetPosition())
        .Where(position => system.HexGrid.GetClosestCell(position) is LogicSector at && at.q == q && at.r == r)
        .Select(position => (LogicVector2?)position)
        .FirstOrDefault();

    // The distance to a point from the hex's planet of that type (any planet when `planetType` is null), or, when the hex
    // holds no such planet, from its Blue Star anomaly, or else its Cerberus base; null when it holds none of them.
    public static double? TargetDistance(LogicSolarSystem system, int q, int r, string planetType, LogicVector2 target)
    {
        double[] distances = Planets(system, q, r)
            .Where(planet => planetType == null || planet.getPlanetData().Name == planetType)
            .Select(planet => Length(planet.GetPosition() - target))
            .ToArray();
        if (distances.Length > 0)
        {
            return distances.Min();
        }
        LogicVector2? other = AnomalyIn(system, q, r) ?? BaseIn(system, q, r);
        return other is LogicVector2 spot ? Length(spot - target) : null;
    }

    // The sector's type, then where its planets and its first asteroid field sit against the sector's centre: the
    // positions come from the random counter, so they tell two results of the same type apart.
    public static string Revealed(LogicSolarSystem system, int q, int r)
    {
        LogicSector sector = system.HexGrid.GetSector(q, r);
        LogicVector2 centre = sector.GetCenterPosition(system.HexGrid);
        string Place(LogicVector2 position)
        {
            LogicVector2 offset = position - centre;
            return $"{Length(offset):0} at {Math.Atan2(offset.y, offset.x) * 180 / Math.PI:0} degrees";
        }
        IEnumerable<string> planets = Planets(system, q, r).Select(planet => $"; {planet.getPlanetData().Name} {Place(planet.GetPosition())}");
        string anomaly = AnomalyIn(system, q, r) is LogicVector2 spot ? $"; Blue Star anomaly {Place(spot)}" : "";
        string station = BaseIn(system, q, r) is LogicVector2 baseSpot ? $"; Cerberus base {Place(baseSpot)}" : "";
        string asteroid = sector.SortedAsteroidFields.Count > 0 ? $"; first asteroid {Place(sector.SortedAsteroidFields.Values[0].GetPosition())}" : "";
        return $"{SectorType(sector)}{string.Concat(planets)}{anomaly}{station}{asteroid}";
    }

    // A smiley face's parts, in degrees clockwise from straight up: each eye 20 to 60 degrees either side of straight up,
    // no mouth field within 40 degrees of an eye, and the mouth spread over a bottom arc 30 + 20 degrees per field wide,
    // 100 at least and 160 at most.
    private const double EyeNearest = 20, EyeFurthest = 60, EyeGap = 40;

    // How far the hex's asteroid fields are from a smiley face around its centre, as the client draws the map (world y up),
    // by FaceScore: 0 is a perfect face, and under about 25 reads as one. Null when the hex holds a planet, whose fields
    // circle the planet rather than the centre (LogicHomeSolarSystemGenerator.CreatePlanetsAndAsteroids), or when
    // FaceScore has none. A sector with no planet places every field on one tilted ellipse around its centre
    // (LogicAsteroidBeltGenerator), so a face there is two fields up top and the rest along the bottom.
    public static double? Face(LogicSolarSystem system, int q, int r)
    {
        LogicSector sector = system.HexGrid.GetSector(q, r);
        if (sector == null || Planets(system, q, r).Any())
        {
            return null;
        }
        LogicVector2 centre = sector.GetCenterPosition(system.HexGrid);
        return FaceScore(sector.SortedAsteroidFields.Values
            .Select(field => field.GetPosition() - centre)
            .Select(offset => Math.Atan2(offset.x, offset.y) * 180 / Math.PI)
            .ToList());
    }

    // `angles`: each field's direction from the centre, in degrees clockwise from straight up. For each pair of fields
    // either side of straight up taken as the eyes, the sum of: how far each eye lies outside EyeNearest to EyeFurthest,
    // half the amount the two fail to mirror each other, the mean distance of the other fields (the mouth, in order)
    // from evenly spaced points along the bottom arc, and how far the nearest mouth field reaches inside EyeGap of each
    // eye. The lowest sum over the pairs; null with fewer than 5 fields or no field either side of straight up.
    public static double? FaceScore(IReadOnlyList<double> angles)
    {
        if (angles.Count < 5)
        {
            return null;
        }
        static double Wrap(double degrees) => ((degrees + 180) % 360 + 360) % 360 - 180;
        static double Outside(double value, double low, double high) => value < low ? low - value : value > high ? value - high : 0;
        double? best = null;
        for (int i = 0; i < angles.Count; i++)
        {
            for (int j = i + 1; j < angles.Count; j++)
            {
                double left = Math.Min(Wrap(angles[i]), Wrap(angles[j]));
                double right = Math.Max(Wrap(angles[i]), Wrap(angles[j]));
                if (left >= 0 || right <= 0)
                {
                    continue;
                }
                double eyes = Outside(-left, EyeNearest, EyeFurthest) + Outside(right, EyeNearest, EyeFurthest) + 0.5 * Math.Abs(left + right);
                // The mouth by its angle from straight down.
                List<double> mouth = angles.Where((_, k) => k != i && k != j).Select(angle => Wrap(angle - 180)).OrderBy(angle => angle).ToList();
                double width = Math.Clamp(30 + 20 * mouth.Count, 100, 160);
                double spread = mouth.Select((angle, k) => Math.Abs(angle - (-width / 2 + width * k / (mouth.Count - 1)))).Average();
                double crowded = new[] { left, right }.Sum(eye => Math.Max(0, EyeGap - mouth.Min(angle => Math.Abs(Wrap(eye - (angle + 180))))));
                double score = eyes + spread + crowded;
                if (best == null || score < best)
                {
                    best = score;
                }
            }
        }
        return best;
    }

    // The smile strategy's limits, in degrees, measured on hexes 26 and 27 (the layouts read as smiley faces, both
    // tilted about 45 degrees): at least SmileClear clear between each eye and the nearer corner of the mouth, the mouth no
    // wider than SmileSpan with no hole wider than SmileHole, its middle within SmileOffCentre of straight opposite the
    // eyes' middle, the eyes SmileEyesNearest to SmileEyesFurthest apart, and the face tilted at most SmileTilt either way.
    private const double SmileClear = 75, SmileSpan = 120, SmileHole = 50, SmileOffCentre = 20, SmileEyesNearest = 55, SmileEyesFurthest = 120,
        SmileTilt = 60;

    // How far the hex's asteroid fields are from a smile around its centre, by SmileScore: 0 is as good as hexes 26 and 27.
    // Null when Face is, and for the same reasons.
    public static double? Smile(LogicSolarSystem system, int q, int r)
    {
        LogicSector sector = system.HexGrid.GetSector(q, r);
        if (sector == null || Planets(system, q, r).Any())
        {
            return null;
        }
        LogicVector2 centre = sector.GetCenterPosition(system.HexGrid);
        return SmileScore(sector.SortedAsteroidFields.Values
            .Select(field => field.GetPosition() - centre)
            .Select(offset => Math.Atan2(offset.x, offset.y) * 180 / Math.PI)
            .ToList());
    }

    // `angles` as for FaceScore. For each pair of neighbouring fields taken as the eyes, with the face tilted no more than
    // SmileTilt, the other fields form the mouth, and the score sums how far the layout falls outside each Smile limit. The
    // lowest sum over those pairs; null with fewer than 5 fields or no such pair. The mouth has no set width, so a short,
    // even arc opposite the eyes scores 0, while fields spread all round the centre score high: they read as a ring.
    public static double? SmileScore(IReadOnlyList<double> angles)
    {
        if (angles.Count < 5)
        {
            return null;
        }
        static double Turn(double degrees) => (degrees % 360 + 360) % 360;
        List<double> sorted = angles.Select(Turn).OrderBy(angle => angle).ToList();
        int count = sorted.Count;
        double? best = null;
        for (int i = 0; i < count; i++)
        {
            double firstEye = sorted[i], secondEye = sorted[(i + 1) % count];
            double eyeGap = Turn(secondEye - firstEye);
            double up = Turn(firstEye + eyeGap / 2);
            if (Math.Min(up, 360 - up) > SmileTilt)
            {
                continue;
            }
            List<double> mouth = Enumerable.Range(i + 2, count - 2).Select(k => sorted[k % count]).ToList();
            double clearAfter = Turn(mouth[0] - secondEye), clearBefore = Turn(firstEye - mouth[^1]);
            double span = 360 - eyeGap - clearAfter - clearBefore;
            double hole = Enumerable.Range(0, mouth.Count - 1).Max(k => Turn(mouth[k + 1] - mouth[k]));
            double score = Math.Max(0, SmileClear - clearAfter) + Math.Max(0, SmileClear - clearBefore)
                + Math.Max(0, span - SmileSpan) + Math.Max(0, hole - SmileHole)
                + Math.Max(0, Math.Abs(clearAfter - clearBefore) / 2 - SmileOffCentre)
                + Math.Max(0, SmileEyesNearest - eyeGap) + Math.Max(0, eyeGap - SmileEyesFurthest);
            if (best == null || score < best)
            {
                best = score;
            }
        }
        return best;
    }

    // The star saved with its server-only fields and loaded into a new one, at the same subtick, with a listener as the
    // client gives every star (ClientSolarSystem).
    public static LogicSolarSystem Copy(LogicSolarSystem system)
    {
        FlatBufferBuilder builder = new FlatBufferBuilder(32768);
        system.SaveToFB(builder, includeServerOnlyFields: true);
        FlatBufferHelper.GetArrayFromFB(builder, out byte[] saved);
        LogicSolarSystem copy = new LogicSolarSystem(system.SolarSystemID);
        copy.LoadFromFB(new ByteBuffer(saved));
        copy.m_currentSubtick = system.CurrentSubtick;
        copy.Listener = new LogicSolarSystemListener();
        return copy;
    }

    private static double Length(LogicVector2 vector) => Math.Sqrt((double)vector.x * vector.x + (double)vector.y * vector.y);

    private static List<(int Q, int R)> NumberedCells()
    {
        List<(int Q, int R)> cells = new List<(int Q, int R)>();
        for (int q = -3; q <= 3; q++)
        {
            for (int r = -3; r <= 3; r++)
            {
                if (Ring(q, r) is >= 1 and <= 3)
                {
                    cells.Add((q, r));
                }
            }
        }
        double Clockwise((int Q, int R) cell)
        {
            double x = 1.5 * cell.Q;
            double up = Math.Sqrt(3) / 2 * cell.Q + Math.Sqrt(3) * cell.R;
            return (Math.Atan2(x, up) + 2 * Math.PI) % (2 * Math.PI);
        }
        return cells.OrderBy(cell => Ring(cell.Q, cell.R)).ThenBy(Clockwise).ToList();
    }

    private static int Ring(int q, int r) => Math.Max(Math.Abs(q), Math.Max(Math.Abs(r), Math.Abs(q + r)));
}
