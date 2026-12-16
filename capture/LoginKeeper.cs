using FlatBuffers;
using Logic;

// The one-off mode `proxy --keep-login <file>`: saves the login of the next account to log in through the proxy, for the
// pilot, in the format of client_lib's CustomFolderAccountInfoProvider (login.info, production server in
// the first of its three slots). The account comes from the server's login result (LogicMessageLoginResult), and the
// player from the same connection's player record (LogicMessageFullPlayerUpdate); the server sends them in either
// order. The login is written only when that player is in no earlier recording, so an account recorded before (a main
// account, whose play is recorded without this mode) is never saved. Sessions recorded in this mode are
// marked in their index (KeepLoginMark) and do not count as earlier recordings. Nothing of the login is printed, and
// Session still withholds the login messages from the recording.
internal sealed class LoginKeeper
{
    private const int FileVersion = 50;
    private const string KeepLoginMark = "--keep-login";

    private sealed class Connection
    {
        public LogicAccount Account;
        public LogicMessageFullPlayerUpdate Player;
    }

    private readonly string m_file;
    private readonly HashSet<long> m_recordedPlayers;
    private readonly Dictionary<Session, Connection> m_connections = new Dictionary<Session, Connection>();
    private readonly object m_lock = new object();
    private bool m_saved;

    public LoginKeeper(string file, string recordings)
    {
        m_file = file;
        if (File.Exists(file))
        {
            throw new InvalidOperationException($"{file} exists already; remove it to keep another login");
        }
        m_recordedPlayers = RecordedPlayers(recordings);
        Console.WriteLine($"keeping the next new account's login in {file}; {m_recordedPlayers.Count} player(s) from earlier recordings are refused");
    }

    public void Observe(Session session, string sender, byte[] plain)
    {
        if (sender != "server" || plain == null)
        {
            return;
        }
        int type = Messages.TypeOf(plain);
        if (type != LogicMessageLoginResult.TYPE && type != LogicMessageFullPlayerUpdate.TYPE)
        {
            return;
        }
        lock (m_lock)
        {
            if (m_saved)
            {
                return;
            }
            if (!m_connections.TryGetValue(session, out Connection connection))
            {
                connection = new Connection();
                m_connections[session] = connection;
                session.Note($"recorded in {KeepLoginMark} mode");
            }
            if (type == LogicMessageLoginResult.TYPE)
            {
                if (Messages.Unpack(plain) is LogicMessageLoginResult result && result.m_resultCode == 0 && result.m_account != null)
                {
                    connection.Account = result.m_account;
                }
            }
            else
            {
                connection.Player ??= Messages.Unpack(plain) as LogicMessageFullPlayerUpdate;
            }
            if (connection.Account == null || connection.Player == null)
            {
                return;
            }
            m_connections.Remove(session);
            if (m_recordedPlayers.Contains(connection.Player.m_playerId) || m_recordedPlayers.Contains(connection.Account.m_Id))
            {
                Console.WriteLine("not kept: this player is in an earlier recording (the main account)");
                session.Note($"{KeepLoginMark} refused a player from an earlier recording");
                return;
            }
            LogicHumanPlayer player = new LogicHumanPlayer { Id = connection.Player.m_playerId };
            player.LoadFromFB(new ByteBuffer(connection.Player.m_playerBinary));
            Directory.CreateDirectory(Path.GetDirectoryName(m_file));
            File.WriteAllText(m_file, $"{FileVersion}!{connection.Account.m_Id}\n{connection.Account.m_password}\n{FileVersion}!-1\n\n{FileVersion}!-1\n");
            File.SetUnixFileMode(m_file, UnixFileMode.UserRead | UnixFileMode.UserWrite);
            m_saved = true;
            Console.WriteLine($"kept the login of {player.Name} in {m_file}");
            session.Note($"{KeepLoginMark} saved this account's login");
        }
    }

    public void Forget(Session session)
    {
        lock (m_lock)
        {
            m_connections.Remove(session);
        }
    }

    private static HashSet<long> RecordedPlayers(string recordings)
    {
        HashSet<long> players = new HashSet<long>();
        int unread = 0;
        foreach (string file in Directory.EnumerateFiles(recordings, $"*-server-{LogicMessageFullPlayerUpdate.TYPE}.bin", SearchOption.AllDirectories))
        {
            string index = Path.Combine(Path.GetDirectoryName(file), "index.tsv");
            if (File.Exists(index) && File.ReadAllText(index).Contains(KeepLoginMark, StringComparison.Ordinal))
            {
                continue;
            }
            try
            {
                players.Add(((LogicMessageFullPlayerUpdate)Messages.Unpack(File.ReadAllBytes(file))).m_playerId);
            }
            catch (Exception)
            {
                unread++;
            }
        }
        if (unread > 0)
        {
            Console.WriteLine($"{unread} recorded player record(s) could not be read");
        }
        return players;
    }
}
