using System;
using System.Drawing;
using System.Net;
using System.Net.Sockets;
using System.Threading;

namespace AO40Launcher
{
    // Whether the OpenPortroid server answers, for the dot on the main screen. Every 30 s a background
    // thread asks both of its ends: the lobby through nginx (HTTP, port 80) and the relay (UDP 18500,
    // a status check answered by "OPNi"). Directly, without the system proxy, as the game does.
    static class ServerStatus
    {
        public const string Host = "openportroid.com";
        public const int UdpPort = 18500;

        public enum State
        {
            Checking,
            Online,   // lobby and relay answer
            Partial,  // the lobby answers, the relay does not
            Offline,  // the lobby does not answer
        }

        public static volatile State Current = State.Checking;
        static Thread thread;

        public static void Start(Action changed)
        {
            if (thread != null)
            {
                return;
            }
            thread = new Thread(() =>
            {
                while (true)
                {
                    State s = Check();
                    if (s != Current)
                    {
                        Current = s;
                        changed();
                    }
                    Thread.Sleep(30000);
                }
            }) { IsBackground = true, Name = "server status" };
            thread.Start();
        }

        // Debug snapshots: one check right now, in this thread.
        public static void CheckNow()
        {
            Current = Check();
        }

        static State Check()
        {
            if (!Lobby())
            {
                return State.Offline;
            }
            return Relay() ? State.Online : State.Partial;
        }

        static bool Lobby()
        {
            try
            {
                var rq = (HttpWebRequest)WebRequest.Create("http://" + Host + "/ao2/gameq?name=launcher");
                rq.Proxy = null;
                rq.Timeout = 5000;
                rq.ReadWriteTimeout = 5000;
                using (var rs = (HttpWebResponse)rq.GetResponse())
                {
                    return rs.StatusCode == HttpStatusCode.OK;
                }
            }
            catch
            {
                return false;
            }
        }

        static bool Relay()
        {
            try
            {
                IPAddress ip = null;
                foreach (IPAddress a in Dns.GetHostAddresses(Host))
                {
                    if (a.AddressFamily == AddressFamily.InterNetwork)
                    {
                        ip = a;
                        break;
                    }
                }
                if (ip == null)
                {
                    return false;
                }
                using (var u = new UdpClient(AddressFamily.InterNetwork))
                {
                    u.Client.ReceiveTimeout = 2000;
                    // "OPNI": a status check, not a sign-in (the statistics do not count it).
                    var d = new byte[] { (byte)'O', (byte)'P', (byte)'N', (byte)'I' };
                    var ep = new IPEndPoint(ip, UdpPort);
                    for (int i = 0; i < 2; i++)
                    {
                        u.Send(d, d.Length, ep);
                        try
                        {
                            var from = new IPEndPoint(IPAddress.Any, 0);
                            byte[] r = u.Receive(ref from);
                            if (r.Length >= 4 && r[0] == 'O' && r[1] == 'P' && r[2] == 'N' && r[3] == 'i')
                            {
                                return true;
                            }
                        }
                        catch (SocketException)
                        {
                        }
                    }
                }
            }
            catch
            {
            }
            return false;
        }

        public static Color DotColor
        {
            get
            {
                switch (Current)
                {
                    case State.Online:
                        return Color.FromArgb(120, 200, 140);
                    case State.Partial:
                        return Color.FromArgb(222, 180, 90);
                    case State.Offline:
                        return Color.FromArgb(232, 104, 96);
                    default:
                        return Color.FromArgb(130, 112, 104);
                }
            }
        }

        public static string Text
        {
            get
            {
                switch (Current)
                {
                    case State.Online:
                        return "Server online";
                    case State.Partial:
                        return "Server online, the relay does not answer";
                    case State.Offline:
                        return "Server not responding";
                    default:
                        return "Checking the server…";
                }
            }
        }
    }
}
