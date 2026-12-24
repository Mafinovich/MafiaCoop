using System;
using System.IO;
using System.Reflection;
using System.Windows;

namespace MafiaCoop.Launcher
{
    public partial class App : Application
    {
        protected override void OnStartup(StartupEventArgs e)
        {
            base.OnStartup(e);
            // Started by another launcher with an administrator's rights, for one thing and without a window
            if (e.Args.Length == 2 && e.Args[0] == ModFiles.InstallArgument)
            {
                var folder = Path.GetFullPath(e.Args[1]);
                Shutdown((int)(GameFolder.Check(folder) == GameState.Ready ? ModFiles.InstallHere(folder) : InstallResult.Failed));
                return;
            }
            if (e.Args.Length == 2 && e.Args[0] == Updater.ReplaceArgument)
            {
                try
                {
                    Updater.Replace(Assembly.GetExecutingAssembly().Location, e.Args[1]);
                    Shutdown(0);
                }
                catch (Exception error) when (error is IOException || error is UnauthorizedAccessException)
                {
                    Shutdown(1);
                }
                return;
            }
            new MainWindow().Show();
        }
    }
}
