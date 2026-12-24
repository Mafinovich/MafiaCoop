using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;

namespace MafiaCoop.Launcher
{
    /// <summary>How the game opens: in a window or over the whole main monitor, and the size of its picture. Each of the two
    /// remembers its own size.</summary>
    class GameScreen
    {
        const int EnumCurrentSettings = -1, SpiGetWorkArea = 0x30;
        const int CaptionHeight = 4, FrameHeight = 33, FrameWidth = 32, FramePadding = 92;

        readonly Settings settings;
        (int Width, int Height) monitor;
        List<(int Width, int Height)> full;
        List<(int Width, int Height)> window;

        public GameScreen(Settings settings)
        {
            this.settings = settings;
            Refresh();
        }

        /// <summary>Asks Windows again: the player may have turned on another monitor or changed its resolution.</summary>
        public void Refresh()
        {
            var mode = new DevMode { Size = (short)Marshal.SizeOf(typeof(DevMode)) };
            monitor = EnumDisplaySettings(null, EnumCurrentSettings, ref mode) ? (mode.Width, mode.Height) : (1280, 720);
            // Of another shape they would be stretched
            var same = new List<(int Width, int Height)>();
            for (var i = 0; EnumDisplaySettings(null, i, ref mode); ++i)
                if (mode.Height >= 480 && mode.Width <= monitor.Width && mode.Height <= monitor.Height
                    && Math.Abs((double)mode.Width / mode.Height - (double)monitor.Width / monitor.Height) < 0.02)
                    same.Add((mode.Width, mode.Height));

            full = same.Where(size => size.Height >= 720).Append(monitor).Distinct().OrderByDescending(size => size.Width).ToList();

            // A window need not be a mode of the monitor: parts of it as well. All of it has to fit, with the frame, over the taskbar
            var room = Room();
            window = same.Concat(new[] { 5.0 / 6, 3.0 / 4, 2.0 / 3, 1.0 / 2 }.Select(Part)).Distinct()
                .Where(size => size.Height >= 480 && size.Width <= room.Width && size.Height <= room.Height)
                .OrderByDescending(size => size.Width).ToList();
            if (window.Count == 0)
                window.Add((640, 480));
        }

        (int Width, int Height) Part(double part) => ((int)Math.Round(monitor.Width * part / 2) * 2, (int)Math.Round(monitor.Height * part / 2) * 2);

        (int Width, int Height) Room()
        {
            var area = new Area();
            if (!SystemParametersInfo(SpiGetWorkArea, 0, ref area, 0))
                return monitor;
            var padding = GetSystemMetrics(FramePadding);
            return (area.Right - area.Left - 2 * (GetSystemMetrics(FrameWidth) + padding),
                area.Bottom - area.Top - 2 * (GetSystemMetrics(FrameHeight) + padding) - GetSystemMetrics(CaptionHeight));
        }

        public bool Full
        {
            get => settings["screen"] == "full";
            set => settings["screen"] = value ? "full" : "window";
        }

        public IReadOnlyList<(int Width, int Height)> Sizes => Full ? full : window;

        public (int Width, int Height) Size
        {
            get
            {
                // Another monitor since: what was chosen may be too large for it
                var chosen = Sizes.Where(size => Key(size) == settings[SizeKey]).ToList();
                if (chosen.Count > 0)
                    return chosen[0];
                return Full ? monitor : window.OrderBy(size => Math.Abs(size.Width - monitor.Width * 2 / 3)).First();
            }
            set => settings[SizeKey] = Key(value);
        }

        /// <summary>For the mod: config.h.</summary>
        public string Arguments => $"-fullscreen {(Full ? 1 : 0)} -size {Key(Size)}";

        public static string Name((int Width, int Height) size) => $"{size.Width} \u00D7 {size.Height}";

        string SizeKey => Full ? "full_size" : "window_size";
        static string Key((int Width, int Height) size) => $"{size.Width}x{size.Height}";

        [StructLayout(LayoutKind.Sequential)]
        struct Area { public int Left, Top, Right, Bottom; }

        [DllImport("user32.dll", EntryPoint = "SystemParametersInfoW")]
        static extern bool SystemParametersInfo(int action, int parameter, ref Area area, int change);

        [DllImport("user32.dll")]
        static extern int GetSystemMetrics(int index);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        static extern bool EnumDisplaySettings(string device, int index, ref DevMode mode);

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct DevMode
        {
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string DeviceName;
            public short SpecVersion, DriverVersion, Size, DriverExtra;
            public int Fields, X, Y, Orientation, FixedOutput;
            public short Color, Duplex, YResolution, TTOption, Collate;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string FormName;
            public short LogPixels;
            public int BitsPerPixel, Width, Height, Flags, Frequency, IcmMethod, IcmIntent, MediaType, DitherType, Reserved1, Reserved2,
                PanningWidth, PanningHeight;
        }
    }
}
