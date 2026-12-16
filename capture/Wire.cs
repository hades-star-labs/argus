using Logic;

// One message on the wire, as TcpConnection frames it: a little-endian ushort length, or 0xFFFF followed by an int32
// length when the payload does not fit, then the payload. `Raw` is the frame exactly as read, so it can be relayed
// byte for byte.
internal sealed class Frame
{
    public byte[] Raw;
    public byte[] Payload;

    // Null when the stream ends cleanly between frames.
    public static async Task<Frame> ReadAsync(Stream stream, CancellationToken token)
    {
        byte[] head = new byte[2];
        if (!await ReadExactAsync(stream, head, token, endAllowed: true))
        {
            return null;
        }
        int length = BitConverter.ToUInt16(head, 0);
        byte[] longLength = Array.Empty<byte>();
        if (length == ushort.MaxValue)
        {
            longLength = new byte[4];
            await ReadExactAsync(stream, longLength, token, endAllowed: false);
            length = BitConverter.ToInt32(longLength, 0);
        }
        byte[] payload = new byte[length];
        await ReadExactAsync(stream, payload, token, endAllowed: false);
        return new Frame { Raw = head.Concat(longLength).Concat(payload).ToArray(), Payload = payload };
    }

    public static byte[] Encode(byte[] payload)
    {
        using MemoryStream stream = new MemoryStream();
        using BinaryWriter writer = new BinaryWriter(stream);
        if (payload.Length + 2 > ushort.MaxValue)
        {
            writer.Write(ushort.MaxValue);
            writer.Write(payload.Length);
        }
        else
        {
            writer.Write((ushort)payload.Length);
        }
        writer.Write(payload);
        return stream.ToArray();
    }

    private static async Task<bool> ReadExactAsync(Stream stream, byte[] buffer, CancellationToken token, bool endAllowed)
    {
        int read = 0;
        while (read < buffer.Length)
        {
            int count = await stream.ReadAsync(buffer.AsMemory(read), token);
            if (count == 0)
            {
                if (read == 0 && endAllowed)
                {
                    return false;
                }
                throw new EndOfStreamException("connection closed inside a message");
            }
            read += count;
        }
        return true;
    }
}

// A message's plain bytes are its type as a ushort, then its own Package() output (TcpConnection.GetSendStream).
internal static class Messages
{
    public static byte[] Pack(LogicMessage message)
    {
        using MemoryStream stream = new MemoryStream();
        using BinaryWriter writer = new BinaryWriter(stream);
        writer.Write((ushort)message.MessageType);
        message.Package(writer);
        writer.Flush();
        return stream.ToArray();
    }

    public static LogicMessage Unpack(byte[] plain)
    {
        using BinaryReader reader = new BinaryReader(new MemoryStream(plain));
        LogicMessage message = Create(reader.ReadUInt16());
        message?.Unpackage(reader);
        return message;
    }

    public static int TypeOf(byte[] plain) => plain.Length >= 2 ? BitConverter.ToUInt16(plain, 0) : -1;

    public static string NameOf(int type) => Create(type)?.GetType().Name ?? "unknown";

    private static LogicMessage Create(int type)
    {
        try
        {
            return LogicMessageGenerator.createMessageFromType(type);
        }
        catch (Exception)
        {
            return null;
        }
    }
}
