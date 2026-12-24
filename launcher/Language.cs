using System;
using System.Globalization;

namespace MafiaCoop.Launcher
{
    /// <summary>The launcher speaks Russian or English; the game it starts is told which (-lang).</summary>
    static class Language
    {
        public static bool Russian { get; set; }

        public static string Code => Russian ? "ru" : "en";

        /// <summary>saved: "ru", "en", or nothing yet: as Windows.</summary>
        public static void Choose(string saved)
        {
            var name = saved == "ru" || saved == "en" ? saved : CultureInfo.CurrentUICulture.TwoLetterISOLanguageName;
            Russian = Array.IndexOf(new[] { "ru", "uk", "be", "kk" }, name) >= 0;
        }

        public static string Pick(string russian, string english) => Russian ? russian : english;
    }
}
