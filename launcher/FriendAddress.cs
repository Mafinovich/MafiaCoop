using System;
using System.Collections.Generic;
using System.Linq;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;

namespace MafiaCoop.Launcher
{
    /// <summary>An address of this computer that friends may reach it by.</summary>
    class FriendAddress
    {
        public string Address, Name;
        public string Key;  // what the settings remember it by, in any language
        public bool ThroughRouter;  // works only with the port open on the router

        // Networks made for playing with friends come first; Tailscale is more often for one's own computers
        static readonly string[] ForFriends = { "Radmin", "Hamachi", "ZeroTier" };
        const string Tailscale = "Tailscale";

        /// <summary>The best one first. router: null while it has not answered, or never will.</summary>
        public static List<FriendAddress> All(Router router)
        {
            var friends = new List<FriendAddress>();
            var others = new List<FriendAddress>();
            var local = new List<FriendAddress>();
            foreach (var network in NetworkInterface.GetAllNetworkInterfaces())
            {
                if (network.OperationalStatus != OperationalStatus.Up || network.NetworkInterfaceType == NetworkInterfaceType.Loopback)
                    continue;
                var properties = network.GetIPProperties();
                var address = properties.UnicastAddresses.Select(a => a.Address)
                    .FirstOrDefault(a => a.AddressFamily == AddressFamily.InterNetwork && !a.ToString().StartsWith("169.254."));
                if (address == null)
                    continue;
                bool Is(string name) => (network.Name + " " + network.Description).IndexOf(name, StringComparison.OrdinalIgnoreCase) >= 0;
                var vpn = ForFriends.FirstOrDefault(Is);
                if (vpn != null)
                    friends.Add(new FriendAddress { Address = address.ToString(), Name = vpn == "Radmin" ? "Radmin VPN" : vpn, Key = vpn == "Radmin" ? "Radmin VPN" : vpn });
                else if (Is(Tailscale))
                    others.Add(new FriendAddress { Address = address.ToString(), Name = Tailscale, Key = Tailscale });
                else if (properties.GatewayAddresses.Any(g => g.Address.AddressFamily == AddressFamily.InterNetwork && !g.Address.Equals(IPAddress.Any)))
                    local.Add(new FriendAddress { Address = address.ToString(), Name = Language.Pick("локальная сеть", "local network"), Key = "локальная сеть" });
            }
            if (router != null)
                friends.Add(new FriendAddress { Address = router.ExternalAddress, Name = Language.Pick("интернет", "internet"), Key = "интернет", ThroughRouter = true });
            return friends.Concat(others).Concat(local).ToList();
        }
    }
}
