using System.Reflection;
using Logic;

// The encryption the game client starts every connection with, taken from the installed client_lib.dll by building a
// client_lib.ServerConnection, whose constructor sets it. It is read at run time so the key is never copied into this
// repository, written to disk or printed.
internal static class StartupKey
{
    public static LogicSymmetricalEncryption Load(string clientLibPath)
    {
        Assembly clientLib = Assembly.LoadFrom(clientLibPath);
        Type connectionType = clientLib.GetType("client_lib.ServerConnection", throwOnError: true);
        ConstructorInfo constructor = connectionType.GetConstructors().Single(c => c.GetParameters().Length == 2);
        TcpConnection connection = (TcpConnection)constructor.Invoke(new object[] { null, 0 });
        return connection.CurrentEncryption;
    }
}
