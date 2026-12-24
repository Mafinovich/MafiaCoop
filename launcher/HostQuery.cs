using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net.Sockets;
using System.Reflection;
using System.Text;
using System.Threading.Tasks;

namespace MafiaCoop.Launcher
{
    /// <summary>What a host plays and how many are in: HostInfo of the mod's net/protocol.h.</summary>
    class HostInfo
    {
        public int Version;
        public bool Story;
        public int Players, MaxPlayers;
        public bool Locked;  // it asks for another password than ours
        public string Place = "", Nick = "";
    }

    /// <summary>Asks a host before the game starts: one bare UDP packet to the game's port, one back.</summary>
    static class HostQuery
    {
        public const int DefaultPort = 27015;

        const uint QueryMagic = 0x5151434D, InfoMagic = 0x4949434D;
        const int PlaceLength = 32, NickLength = 48, RideLength = 12;  // the ride is for the game
        const int VersionEnd = 10;  // the same in every version of the mod; the rest only in ours
        const int InfoSize = VersionEnd + 3 + PlaceLength + NickLength + RideLength + 1;
        const int RepeatMs = 500;

        /// <summary>The mod's protocol this launcher was built with.</summary>
        public static readonly int Protocol = int.Parse(Assembly.GetExecutingAssembly()
            .GetCustomAttributes<AssemblyMetadataAttribute>().First(a => a.Key == "Protocol").Value);

        /// <summary>Null: nobody answered.</summary>
        public static async Task<HostInfo> Ask(string host, int port, int timeoutMs, string password = "")
        {
            var token = (uint)Guid.NewGuid().GetHashCode();
            var query = new byte[InfoSize];
            BitConverter.GetBytes(QueryMagic).CopyTo(query, 0);
            BitConverter.GetBytes(token).CopyTo(query, 4);
            BitConverter.GetBytes(HashOf(password)).CopyTo(query, 8);

            using (var socket = new UdpClient(AddressFamily.InterNetwork))
            {
                try
                {
                    await Task.Run(() => socket.Connect(host, port));  // looks the name up
                }
                catch (SocketException)
                {
                    return null;
                }

                var watch = Stopwatch.StartNew();
                Task<UdpReceiveResult> answer = null;
                while (watch.ElapsedMilliseconds < timeoutMs)
                {
                    try
                    {
                        await socket.SendAsync(query, query.Length);
                        answer = answer ?? socket.ReceiveAsync();
                        if (await Task.WhenAny(answer, Task.Delay(RepeatMs)) != answer)
                            continue;
                        var info = Read((await answer).Buffer, token);
                        answer = null;
                        if (info != null)
                            return info;
                    }
                    catch (SocketException)
                    {
                        // Nobody listens on that port (yet): Windows says so at once
                        answer = null;
                        await Task.Delay(RepeatMs);
                    }
                }
                Forget(answer);
                return null;
            }
        }

        // The socket closes under a read still waiting: its error is nobody's business
        static void Forget(Task task)
        {
            task?.ContinueWith(t => t.Exception, TaskContinuationOptions.OnlyOnFaulted);
        }

        static HostInfo Read(byte[] data, uint token)
        {
            if (data.Length < VersionEnd || BitConverter.ToUInt32(data, 0) != InfoMagic || BitConverter.ToUInt32(data, 4) != token)
                return null;
            var info = new HostInfo { Version = BitConverter.ToUInt16(data, 8) };
            if (info.Version != Protocol)
                return info;
            if (data.Length != InfoSize)
                return null;
            info.Story = data[VersionEnd] == 2;
            info.Players = data[VersionEnd + 1];
            info.MaxPlayers = data[VersionEnd + 2];
            info.Place = Text(data, VersionEnd + 3, PlaceLength);
            info.Nick = Text(data, VersionEnd + 3 + PlaceLength, NickLength);
            info.Locked = data[InfoSize - 1] != 0;
            return info;
        }

        // As HashOf of the mod's net/protocol.h
        static ulong HashOf(string password)
        {
            if (password == "")
                return 0;
            var hash = 0xCBF29CE484222325ul;
            foreach (var letter in Encoding.UTF8.GetBytes(password))
                hash = unchecked((hash ^ letter) * 0x100000001B3ul);
            return hash;
        }

        static string Text(byte[] data, int start, int length)
        {
            var end = Array.IndexOf(data, (byte)0, start, length);
            return Encoding.UTF8.GetString(data, start, (end < 0 ? start + length : end) - start);
        }
    }
}
