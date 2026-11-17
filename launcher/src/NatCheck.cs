using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Threading;

namespace AO40Launcher
{
    // Whether OpenPortroid suits this PC, before playing: the Network page's connection check.
    //
    // NAT: one UDP socket asks two public STUN servers (different addresses) for its address as
    // they see it. The same outside port for both: the router keeps one port per socket whoever it
    // talks to (endpoint-independent mapping), so NAT punching works with most partners and the game
    // goes straight between the PCs. A different port each: a symmetric NAT - straight only with a
    // partner whose router is open, else through the server. No NAT at all: the address is this
    // PC's own.
    //
    // Ping: the same socket's "OPNI" status checks to the OpenPortroid relay (answered by "OPNi",
    // not counted as a player). Through the relay a packet goes partner -> server -> this PC, so the
    // delay there is about this ping plus the partner's.
    //
    // The STUN servers see this PC's address (as any server it talks to); nothing else is sent.
    static class NatCheck
    {
        public enum Nat
        {
            Unknown,   // the STUN servers did not answer (UDP to them blocked?)
            Open,      // no NAT: the public address is this PC's
            Easy,      // one outside port for every partner: punching works
            Symmetric, // a port per partner: punching mostly fails, the relay carries the game
        }

        public class Result
        {
            public Nat Nat = Nat.Unknown;
            public int PingMs = -1; // median to the relay; -1: no answer (UDP to it blocked)
            public string Public;   // outside address as a STUN server saw it
        }

        static readonly string[][] Stun =
        {
            new[] { "stun.cloudflare.com", "3478" },
            new[] { "stun.l.google.com", "19302" },
            new[] { "stun.nextcloud.com", "3478" },
        };

        static readonly object gate = new object();
        static Result last;
        static bool busy;

        // The last result (null before the first check ends). Starts a check when none has run;
        // `changed` is called (off the UI thread) when it ends.
        public static Result Get(Action changed, out bool running)
        {
            lock (gate)
            {
                if (last == null && !busy)
                {
                    Begin(changed);
                }
                running = busy;
                return last;
            }
        }

        // The "Check" button: a new check now.
        public static void Recheck(Action changed)
        {
            lock (gate)
            {
                if (!busy)
                {
                    Begin(changed);
                }
            }
        }

        // Debug snapshots: a check that has ended (or `ms` passed).
        public static void Wait(int ms)
        {
            bool running;
            Get(() => { }, out running);
            var until = DateTime.UtcNow.AddMilliseconds(ms);
            while (DateTime.UtcNow < until)
            {
                lock (gate)
                {
                    if (!busy)
                    {
                        return;
                    }
                }
                Thread.Sleep(50);
            }
        }

        static void Begin(Action changed)
        {
            busy = true;
            var th = new Thread(() =>
            {
                Result r;
                try
                {
                    r = Run();
                }
                catch
                {
                    r = new Result();
                }
                lock (gate)
                {
                    last = r;
                    busy = false;
                }
                changed();
            }) { IsBackground = true, Name = "nat check" };
            th.Start();
        }

        static Result Run()
        {
            var r = new Result();
            using (var u = new UdpClient(new IPEndPoint(IPAddress.Any, 0)))
            {
                u.Client.ReceiveTimeout = 1500;
                // Mapped addresses from STUN servers with different IPs.
                var seen = new List<IPEndPoint>();
                var serverIps = new HashSet<string>();
                foreach (string[] s in Stun)
                {
                    if (seen.Count >= 2)
                    {
                        break;
                    }
                    IPAddress ip = V4(s[0]);
                    if (ip == null || !serverIps.Add(ip.ToString()))
                    {
                        continue;
                    }
                    IPEndPoint mapped = Binding(u, new IPEndPoint(ip, int.Parse(s[1])));
                    if (mapped != null)
                    {
                        seen.Add(mapped);
                    }
                }
                if (seen.Count > 0)
                {
                    r.Public = seen[0].ToString();
                    int local = ((IPEndPoint)u.Client.LocalEndPoint).Port;
                    if (IsLocalAddress(seen[0].Address) && seen[0].Port == local)
                    {
                        r.Nat = Nat.Open;
                    }
                    else if (seen.Count >= 2)
                    {
                        r.Nat = seen.All(e => e.Equals(seen[0])) ? Nat.Easy : Nat.Symmetric;
                    }
                }
                r.PingMs = Ping(u);
            }
            return r;
        }

        static IPAddress V4(string host)
        {
            try
            {
                return Dns.GetHostAddresses(host).FirstOrDefault(a => a.AddressFamily == AddressFamily.InterNetwork);
            }
            catch
            {
                return null;
            }
        }

        static bool IsLocalAddress(IPAddress a)
        {
            try
            {
                return Dns.GetHostAddresses(Dns.GetHostName()).Any(x => x.Equals(a));
            }
            catch
            {
                return false;
            }
        }

        // A STUN Binding request (RFC 5389); the XOR-MAPPED-ADDRESS (or MAPPED-ADDRESS) of the answer.
        static IPEndPoint Binding(UdpClient u, IPEndPoint server)
        {
            var tx = new byte[12];
            new Random().NextBytes(tx);
            var req = new byte[20];
            req[1] = 0x01; // Binding request, length 0
            req[4] = 0x21; req[5] = 0x12; req[6] = 0xA4; req[7] = 0x42; // magic cookie
            Array.Copy(tx, 0, req, 8, 12);
            for (int attempt = 0; attempt < 2; attempt++)
            {
                try
                {
                    u.Send(req, req.Length, server);
                    var until = DateTime.UtcNow.AddMilliseconds(1500);
                    while (DateTime.UtcNow < until)
                    {
                        var from = new IPEndPoint(IPAddress.Any, 0);
                        byte[] a = u.Receive(ref from);
                        IPEndPoint e = Parse(a, tx);
                        if (e != null)
                        {
                            return e;
                        }
                    }
                }
                catch (SocketException)
                {
                }
            }
            return null;
        }

        static IPEndPoint Parse(byte[] a, byte[] tx)
        {
            if (a.Length < 20 || a[0] != 0x01 || a[1] != 0x01 || a[4] != 0x21 || a[5] != 0x12 || a[6] != 0xA4 || a[7] != 0x42)
            {
                return null;
            }
            for (int i = 0; i < 12; i++)
            {
                if (a[8 + i] != tx[i])
                {
                    return null;
                }
            }
            int len = a[2] << 8 | a[3];
            IPEndPoint plain = null;
            for (int at = 20; at + 4 <= Math.Min(a.Length, 20 + len);)
            {
                int type = a[at] << 8 | a[at + 1], alen = a[at + 2] << 8 | a[at + 3];
                int v = at + 4;
                if (v + alen > a.Length)
                {
                    break;
                }
                if ((type == 0x0020 || type == 0x0001) && alen >= 8 && a[v + 1] == 0x01) // IPv4
                {
                    int port = a[v + 2] << 8 | a[v + 3];
                    var ip = new byte[] { a[v + 4], a[v + 5], a[v + 6], a[v + 7] };
                    if (type == 0x0020)
                    {
                        port ^= 0x2112;
                        ip[0] ^= 0x21; ip[1] ^= 0x12; ip[2] ^= 0xA4; ip[3] ^= 0x42;
                        return new IPEndPoint(new IPAddress(ip), port);
                    }
                    plain = new IPEndPoint(new IPAddress(ip), port);
                }
                at = v + ((alen + 3) & ~3);
            }
            return plain;
        }

        // The median of a few status checks to the relay, in ms; -1 when none is answered.
        static int Ping(UdpClient u)
        {
            IPAddress ip = V4(ServerStatus.Host);
            if (ip == null)
            {
                return -1;
            }
            var ep = new IPEndPoint(ip, ServerStatus.UdpPort);
            var d = new byte[] { (byte)'O', (byte)'P', (byte)'N', (byte)'I' };
            var times = new List<int>();
            for (int i = 0; i < 5; i++)
            {
                var sw = Stopwatch.StartNew();
                try
                {
                    u.Send(d, d.Length, ep);
                    while (sw.ElapsedMilliseconds < 1500)
                    {
                        var from = new IPEndPoint(IPAddress.Any, 0);
                        byte[] r = u.Receive(ref from);
                        if (r.Length >= 4 && r[0] == 'O' && r[1] == 'P' && r[2] == 'N' && r[3] == 'i')
                        {
                            times.Add((int)sw.ElapsedMilliseconds);
                            break;
                        }
                    }
                }
                catch (SocketException)
                {
                }
                Thread.Sleep(100);
            }
            if (times.Count == 0)
            {
                return -1;
            }
            times.Sort();
            return times[times.Count / 2];
        }

        // Above this ping a game through the relay (this ping plus the partner's) gets laggy.
        public const int SlowPingMs = 100;

        // The Network page's text: what was found and what to choose.
        public static string Text(Result r, bool running)
        {
            if (r == null)
            {
                return L.T("Checking the connection to the OpenPortroid server…");
            }
            string ping = r.PingMs < 0 ? L.T("the server's relay does not answer") : L.F("ping to the server {0} ms", r.PingMs);
            string head;
            switch (r.Nat)
            {
                case Nat.Open:
                    head = L.T("No NAT: your PC is reachable from the internet.");
                    break;
                case Nat.Easy:
                    head = L.T("NAT: normal. The game will go straight between the PCs with most partners.");
                    break;
                case Nat.Symmetric:
                    head = L.T("NAT: symmetric. With most partners the game will go through the server.");
                    break;
                default:
                    head = L.T("NAT: unknown (the STUN servers did not answer).");
                    break;
            }
            string advice;
            if (r.PingMs < 0)
            {
                advice = L.T("UDP to the server is blocked: OpenPortroid will not work here. Use LAN with Radmin VPN or ZeroTier.");
            }
            else if (r.Nat == Nat.Open || r.Nat == Nat.Easy)
            {
                advice = L.T("OpenPortroid suits you; the server's ping matters only if the partner's router is strict.");
            }
            else if (r.PingMs > SlowPingMs)
            {
                advice = L.T("Through the server the delay is about your ping plus the partner's: this will lag. " +
                             "Better: LAN with Radmin VPN or ZeroTier.");
            }
            else
            {
                advice = L.T("Through the server the delay is about your ping plus the partner's: playable.");
            }
            return (running ? L.T("Checking again…") + " " : "") + head + " " + Capital(ping) + ". " + advice;
        }

        static string Capital(string s)
        {
            return string.IsNullOrEmpty(s) ? s : char.ToUpper(s[0]) + s.Substring(1);
        }
    }
}
