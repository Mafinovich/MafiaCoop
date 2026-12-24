using System;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Threading.Tasks;
using System.Xml.Linq;

namespace MafiaCoop.Launcher
{
    /// <summary>The home router over UPnP: the address the internet sees, and the game's port open while we host.</summary>
    class Router
    {
        const int TimeoutMs = 3000;
        const int LeaseSeconds = 12 * 3600;  // if the launcher is gone before the game, the router closes the port itself
        static readonly string[] Services = { "urn:schemas-upnp-org:service:WANIPConnection:1",
            "urn:schemas-upnp-org:service:WANIPConnection:2", "urn:schemas-upnp-org:service:WANPPPConnection:1" };

        public string ExternalAddress { get; private set; }

        Uri control;
        string service;
        string ownAddress;  // ours, as the router sees it
        int openPort;

        /// <summary>Null: no router that talks, or the internet does not reach it either.</summary>
        public static async Task<Router> Find()
        {
            try
            {
                return await Task.Run(() => Discover());
            }
            catch (Exception e) when (IsNetwork(e))
            {
                return null;
            }
        }

        public async Task<bool> Open(int port)
        {
            return await Task.Run(() =>
            {
                foreach (var lease in new[] { LeaseSeconds, 0 })  // some routers know only leases without an end
                {
                    try
                    {
                        Call("AddPortMapping", new XElement("NewRemoteHost"), new XElement("NewExternalPort", port), new XElement("NewProtocol", "UDP"),
                            new XElement("NewInternalPort", port), new XElement("NewInternalClient", ownAddress), new XElement("NewEnabled", 1),
                            new XElement("NewPortMappingDescription", "Mafia COOP"), new XElement("NewLeaseDuration", lease));
                        openPort = port;
                        return true;
                    }
                    catch (Exception e) when (IsNetwork(e))
                    {
                    }
                }
                return false;
            });
        }

        public async Task Close()
        {
            if (openPort == 0)
                return;
            var port = openPort;
            openPort = 0;
            await Task.Run(() =>
            {
                try
                {
                    Call("DeletePortMapping", new XElement("NewRemoteHost"), new XElement("NewExternalPort", port), new XElement("NewProtocol", "UDP"));
                }
                catch (Exception e) when (IsNetwork(e))
                {
                }
            });
        }

        static bool IsNetwork(Exception e) =>
            e is SocketException || e is WebException || e is IOException || e is System.Xml.XmlException || e is UriFormatException;

        static Router Discover()
        {
            // The router is on the network that leads to the internet: no packet is sent by this Connect
            IPAddress own;
            using (var probe = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp))
            {
                probe.Connect("192.0.2.1", 9);
                own = ((IPEndPoint)probe.LocalEndPoint).Address;
            }

            using (var socket = new UdpClient(new IPEndPoint(own, 0)))
            {
                socket.Client.ReceiveTimeout = TimeoutMs;
                var ask = Encoding.ASCII.GetBytes("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\n"
                    + "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n");
                var group = new IPEndPoint(IPAddress.Parse("239.255.255.250"), 1900);
                socket.Send(ask, ask.Length, group);
                socket.Send(ask, ask.Length, group);
                for (var tries = 0; tries < 8; ++tries)
                {
                    var from = new IPEndPoint(IPAddress.Any, 0);
                    var answer = Encoding.ASCII.GetString(socket.Receive(ref from));
                    var location = answer.Split('\n').FirstOrDefault(l => l.StartsWith("LOCATION:", StringComparison.OrdinalIgnoreCase));
                    if (location == null || !Uri.TryCreate(location.Substring(9).Trim(), UriKind.Absolute, out var description))
                        continue;
                    // Only the one that answered: not whatever address it names
                    if (description.Scheme != "http" || description.Host != from.Address.ToString())
                        continue;
                    var router = Describe(description, own.ToString());
                    if (router != null)
                        return router;
                }
            }
            return null;
        }

        static Router Describe(Uri description, string own)
        {
            var request = WebRequest.CreateHttp(description);
            request.Timeout = request.ReadWriteTimeout = TimeoutMs;
            request.Proxy = null;
            XDocument device;
            using (var response = request.GetResponse())
            using (var stream = response.GetResponseStream())
                device = XDocument.Load(stream);

            var found = device.Descendants().Where(e => e.Name.LocalName == "service")
                .FirstOrDefault(s => Services.Contains(Child(s, "serviceType")));
            var path = found == null ? null : Child(found, "controlURL");
            if (string.IsNullOrEmpty(path) || !Uri.TryCreate(description, path, out var control) || control.Host != description.Host)
                return null;
            var router = new Router { control = control, service = Child(found, "serviceType"), ownAddress = own };
            var external = router.Call("GetExternalIPAddress").Descendants().FirstOrDefault(e => e.Name.LocalName == "NewExternalIPAddress")?.Value;
            router.ExternalAddress = external;
            return IPAddress.TryParse(external, out var address) && IsPublic(address) ? router : null;
        }

        static string Child(XElement element, string name) =>
            element.Elements().FirstOrDefault(e => e.Name.LocalName == name)?.Value.Trim();

        // Behind the provider's own router (a "grey" address) opening ours changes nothing
        static bool IsPublic(IPAddress address)
        {
            var b = address.GetAddressBytes();
            return b.Length == 4 && b[0] != 0 && b[0] != 10 && b[0] != 127 && !(b[0] == 192 && b[1] == 168) && !(b[0] == 172 && b[1] >= 16 && b[1] < 32)
                && !(b[0] == 100 && b[1] >= 64 && b[1] < 128) && !(b[0] == 169 && b[1] == 254);
        }

        XDocument Call(string action, params XElement[] arguments)
        {
            XNamespace soap = "http://schemas.xmlsoap.org/soap/envelope/", ns = service;
            var body = Encoding.UTF8.GetBytes("<?xml version=\"1.0\"?>" + new XElement(soap + "Envelope",
                new XAttribute(XNamespace.Xmlns + "s", soap), new XAttribute(soap + "encodingStyle", "http://schemas.xmlsoap.org/soap/encoding/"),
                new XElement(soap + "Body", new XElement(ns + action, new XAttribute(XNamespace.Xmlns + "u", ns), arguments))));
            var request = WebRequest.CreateHttp(control);
            request.Method = "POST";
            request.ContentType = "text/xml; charset=\"utf-8\"";
            request.Headers["SOAPAction"] = "\"" + service + "#" + action + "\"";
            request.Timeout = request.ReadWriteTimeout = TimeoutMs;
            request.Proxy = null;
            request.ServicePoint.Expect100Continue = false;
            using (var stream = request.GetRequestStream())
                stream.Write(body, 0, body.Length);
            using (var response = request.GetResponse())
            using (var stream = response.GetResponseStream())
                return XDocument.Load(stream);
        }
    }
}
