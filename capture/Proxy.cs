using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using Logic;

// Stands between the game client and its server. The game's connection (TcpConnection, ServerConnection and
// ClientApplication in client_lib) is plain TCP without TLS. Every frame is AES-encrypted: first with a startup key
// built into the client, then with a session key. The client sends a fresh RSA public key in
// LogicMessageRequestConnection, the server answers with the session key wrapped to that key (PKCS#1 v1.5 key
// exchange) in LogicMessageRequestConnectionResponse, and both sides switch to it. The proxy gives the server its own
// RSA key instead, unwraps the session key, wraps it again for the client, and relays every other frame unchanged
// while recording a decrypted copy.
internal sealed class Proxy
{
    private readonly string m_outFolder;
    private readonly LogicSymmetricalEncryption m_startup;
    private readonly LoginKeeper m_keeper;
    private int m_connections;

    // `startup` is the client's startup encryption (StartupKey), or null for a peer that starts in the clear. `keeper`
    // is set only in the one-off --keep-login mode.
    public Proxy(string outFolder, LogicSymmetricalEncryption startup, LoginKeeper keeper = null)
    {
        m_outFolder = outFolder;
        m_startup = startup;
        m_keeper = keeper;
    }

    public static TcpListener Listen(int port)
    {
        TcpListener listener = new TcpListener(IPAddress.Any, port);
        listener.Start();
        return listener;
    }

    public async Task ServeAsync(TcpListener listener, string upstreamHost, int upstreamPort, CancellationToken token)
    {
        try
        {
            while (!token.IsCancellationRequested)
            {
                TcpClient client = await listener.AcceptTcpClientAsync(token);
                _ = Task.Run(() => HandleAsync(client, upstreamHost, upstreamPort, token), token);
            }
        }
        catch (OperationCanceledException)
        {
        }
        finally
        {
            listener.Stop();
        }
    }

    private async Task HandleAsync(TcpClient client, string upstreamHost, int upstreamPort, CancellationToken token)
    {
        int number = Interlocked.Increment(ref m_connections);
        Session session = new Session(Path.Combine(m_outFolder, $"session-{DateTime.UtcNow:yyyyMMdd-HHmmss}-{number}"));
        Console.WriteLine($"connection {number}: recording to {session.Folder}");
        using (client)
        using (TcpClient upstream = new TcpClient { NoDelay = true })
        {
            client.NoDelay = true;
            try
            {
                await upstream.ConnectAsync(upstreamHost, upstreamPort, token);
                NetworkStream fromClient = client.GetStream();
                NetworkStream toServer = upstream.GetStream();
                Handshake handshake = new Handshake { Encryption = m_startup };
                Task up = RelayAsync(fromClient, toServer, "client", handshake, session, m_keeper, token);
                Task down = RelayAsync(toServer, fromClient, "server", handshake, session, m_keeper, token);
                await Task.WhenAny(up, down);
            }
            catch (Exception error) when (error is IOException or SocketException or OperationCanceledException or CryptographicException)
            {
                session.Note($"connection ended: {error.Message}");
            }
        }
        m_keeper?.Forget(session);
        session.Close();
        Console.WriteLine($"connection {number}: closed after {session.Count} messages");
    }

    // One connection's key exchange. Until the session key arrives, frames use the startup encryption, so the
    // connection request and its response are recognised whenever they pass. The client switches to the session key
    // only after it has the response, and the response is forwarded only after Encryption is set to the session key,
    // so every frame is decrypted with the key it was sent with.
    private sealed class Handshake
    {
        public RSACryptoServiceProvider ProxyKey;
        public byte[] ClientKey;
        public volatile LogicSymmetricalEncryption Encryption;
        public volatile bool SessionKeyKnown;
    }

    private static async Task RelayAsync(Stream from, Stream to, string sender, Handshake handshake, Session session, LoginKeeper keeper, CancellationToken token)
    {
        while (true)
        {
            Frame frame = await Frame.ReadAsync(from, token);
            if (frame == null)
            {
                return;
            }
            byte[] forward = frame.Raw;
            LogicSymmetricalEncryption encryption = handshake.Encryption;
            byte[] plain = Decrypt(encryption, frame.Payload);
            if (!handshake.SessionKeyKnown && plain != null)
            {
                LogicMessage message = TryUnpack(plain);
                if (sender == "client" && message is LogicMessageRequestConnection request)
                {
                    handshake.ClientKey = request.publicKey;
                    handshake.ProxyKey = new RSACryptoServiceProvider();
                    request.publicKey = handshake.ProxyKey.ExportCspBlob(includePrivateParameters: false);
                    forward = Frame.Encode(Encrypt(encryption, Messages.Pack(request)));
                }
                else if (sender == "server" && message is LogicMessageRequestConnectionResponse response && handshake.ProxyKey != null)
                {
                    byte[] sessionKey = new RSAPKCS1KeyExchangeDeformatter(handshake.ProxyKey).DecryptKeyExchange(response.EncryptedSessionKey);
                    using RSACryptoServiceProvider clientPublic = new RSACryptoServiceProvider();
                    clientPublic.ImportCspBlob(handshake.ClientKey);
                    response.EncryptedSessionKey = new RSAPKCS1KeyExchangeFormatter(clientPublic).CreateKeyExchange(sessionKey);
                    forward = Frame.Encode(Encrypt(encryption, Messages.Pack(response)));
                    handshake.Encryption = new LogicSymmetricalEncryption(sessionKey, response.IV);
                    handshake.SessionKeyKnown = true;
                }
            }
            await to.WriteAsync(forward, token);
            keeper?.Observe(session, sender, plain);
            session.Record(sender, plain, frame.Payload.Length);
        }
    }

    // Null encryption means the frame is in the clear.
    private static byte[] Decrypt(LogicSymmetricalEncryption encryption, byte[] payload)
    {
        if (encryption == null)
        {
            return payload;
        }
        try
        {
            return encryption.Decrypt(payload);
        }
        catch (CryptographicException)
        {
            return null;
        }
    }

    private static byte[] Encrypt(LogicSymmetricalEncryption encryption, byte[] plain) => encryption == null ? plain : encryption.Encrypt(plain);

    private static LogicMessage TryUnpack(byte[] plain)
    {
        try
        {
            return Messages.Unpack(plain);
        }
        catch (Exception)
        {
            return null;
        }
    }
}

// One client connection's record. index.tsv lists every message (seconds since the connection opened, sender, type,
// class, size on the wire, file), and each message's decrypted bytes go to a file of their own, except WithheldTypes.
// A star system arriving in LogicMessageSolarSystemData is also described as JSON (SystemExport), and so is the
// player's own record in LogicMessageFullPlayerUpdate (PlayerExport).
internal sealed class Session
{
    // Never written to disk: the login (account ID and password), the social login, the login result (the account
    // record), the handshake (keys), and linking a device: the link code asked for (10059), given (20031) and entered
    // (10058, 10118), and the linked account's login (20024).
    public static readonly HashSet<int> WithheldTypes = new HashSet<int>
    {
        LogicMessageRequestLogin.TYPE, LogicMessageTryLoginWithSocialInfo.TYPE, LogicMessageLoginResult.TYPE,
        LogicMessageRequestConnection.TYPE, LogicMessageRequestConnectionResponse.TYPE, LogicMessageRequestNewLinkCode.TYPE,
        LogicMessageNotifyClientOfLinkCode.TYPE, LogicMessageLinkToDeviceWithCode.TYPE,
        LogicMessageLinkToDeviceWithCode_NoExistingAccount.TYPE, LogicMessageFoundOtherBoundAccount.TYPE,
    };

    private readonly object m_lock = new object();
    private readonly StreamWriter m_index;
    private readonly DateTime m_opened = DateTime.UtcNow;

    public string Folder { get; }
    public int Count { get; private set; }

    public Session(string folder)
    {
        Folder = folder;
        Directory.CreateDirectory(folder);
        m_index = new StreamWriter(Path.Combine(folder, "index.tsv")) { AutoFlush = true };
        m_index.WriteLine("seconds\tsender\ttype\tclass\tbytes\tfile");
    }

    public void Record(string sender, byte[] plain, int wireBytes)
    {
        lock (m_lock)
        {
            Count++;
            string seconds = (DateTime.UtcNow - m_opened).TotalSeconds.ToString("0.000", System.Globalization.CultureInfo.InvariantCulture);
            if (plain == null)
            {
                m_index.WriteLine($"{seconds}\t{sender}\t\t(not decrypted)\t{wireBytes}\t");
                return;
            }
            int type = Messages.TypeOf(plain);
            string file = WithheldTypes.Contains(type) ? "(withheld)" : $"{Count:D5}-{sender}-{type}.bin";
            m_index.WriteLine($"{seconds}\t{sender}\t{type}\t{Messages.NameOf(type)}\t{wireBytes}\t{file}");
            if (WithheldTypes.Contains(type))
            {
                return;
            }
            File.WriteAllBytes(Path.Combine(Folder, file), plain);
            if (type == LogicMessageSolarSystemData.TYPE)
            {
                SystemExport.TryWrite(plain, Path.Combine(Folder, $"{Count:D5}-system"));
            }
            if (type == LogicMessageFullPlayerUpdate.TYPE)
            {
                PlayerExport.TryWrite(plain, Path.Combine(Folder, $"{Count:D5}-player"));
            }
        }
    }

    public void Note(string text)
    {
        lock (m_lock)
        {
            m_index.WriteLine($"# {text}");
        }
    }

    public void Close()
    {
        lock (m_lock)
        {
            m_index.Dispose();
        }
    }
}
