using System.Collections;
using System.Reflection;
using System.Text;
using Logic;

// One recorded message, readable: its bytes as a hex dump (the first 256), then the fields the game's own message
// class reads from them, two levels deep. Byte arrays show their length and first bytes, lists their count and first
// few items.
internal static class Show
{
    public static void Print(string file)
    {
        byte[] plain = File.ReadAllBytes(file);
        int type = Messages.TypeOf(plain);
        Console.WriteLine($"{Path.GetFileName(file)}: type {type} ({Messages.NameOf(type)}), {plain.Length} bytes");
        for (int offset = 0; offset < Math.Min(plain.Length, 256); offset += 16)
        {
            byte[] row = plain.Skip(offset).Take(16).ToArray();
            string hex = string.Join(" ", row.Select(b => b.ToString("x2")));
            string text = new string(row.Select(b => b >= 32 && b < 127 ? (char)b : '.').ToArray());
            Console.WriteLine($"  {offset:x4}  {hex,-47}  {text}");
        }
        if (plain.Length > 256)
        {
            Console.WriteLine($"  ... {plain.Length - 256} more bytes");
        }
        LogicMessage message = Messages.Unpack(plain);
        if (message != null)
        {
            Console.WriteLine("fields:");
            Dump(message, 1, 2);
        }
    }

    private static void Dump(object value, int indent, int depth)
    {
        string pad = new string(' ', indent * 2);
        for (Type type = value.GetType(); type != null && type != typeof(object); type = type.BaseType)
        {
            foreach (FieldInfo field in type.GetFields(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly))
            {
                if (typeof(Delegate).IsAssignableFrom(field.FieldType))
                {
                    continue;
                }
                object item = field.GetValue(value);
                Console.WriteLine($"{pad}{field.Name} = {Describe(item)}");
                if (depth > 1 && item != null && !IsSimple(item) && item is not IEnumerable)
                {
                    Dump(item, indent + 1, depth - 1);
                }
            }
        }
    }

    private static bool IsSimple(object value) => value is string || value.GetType().IsPrimitive || value.GetType().IsEnum || value is DateTime || value is Guid;

    private static string Describe(object value)
    {
        switch (value)
        {
            case null:
                return "null";
            case string text:
                return $"\"{text}\"";
            case byte[] bytes:
                return $"{bytes.Length} bytes [{string.Join(" ", bytes.Take(16).Select(b => b.ToString("x2")))}{(bytes.Length > 16 ? " ..." : "")}]";
            case IEnumerable list:
                List<object> items = list.Cast<object>().ToList();
                StringBuilder builder = new StringBuilder($"{value.GetType().Name} of {items.Count}");
                if (items.Count > 0)
                {
                    builder.Append(": ").Append(string.Join(", ", items.Take(4).Select(i => i == null ? "null" : IsSimple(i) ? i.ToString() : i.GetType().Name)));
                    builder.Append(items.Count > 4 ? ", ..." : "");
                }
                return builder.ToString();
            default:
                return IsSimple(value) ? value.ToString() : value.GetType().Name;
        }
    }
}
