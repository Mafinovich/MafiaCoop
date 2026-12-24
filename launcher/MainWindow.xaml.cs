using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media.Animation;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Microsoft.Win32;
using static MafiaCoop.Launcher.Language;

namespace MafiaCoop.Launcher
{
    public partial class MainWindow : Window
    {
        const int DayPhotos = 4, NightPhotos = 2;  // assets\day1.jpg.., night1.jpg..: a theme has its own
        const int AskMs = 4000;

        readonly Settings settings = new Settings();
        readonly DispatcherTimer gameTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(2) };

        bool light;
        int photo;
        string folder;
        Router router;
        List<FriendAddress> addresses = new List<FriendAddress>();
        int addressIndex;
        Process game;
        bool hosting;
        bool busy;
        bool waiting;  // for the host to choose where we play
        bool wantsFolder;  // the last error: the button asks for the game's folder
        readonly GameScreen screen;
        readonly Updater updater;
        string update;     // a newer launcher, downloaded and checked: takes our place once nothing runs

        public MainWindow()
        {
            Choose(settings["language"]);
            InitializeComponent();
            FitScreen();
            ShowLanguage();

            Nick.Text = settings["nick"] != "" ? settings["nick"] : CleanNick(Environment.UserName);
            HostAddressBox.Text = settings["host"];
            HostPassword.Text = settings["password"];
            JoinPassword.Text = settings["hostpassword"];
            light = settings["theme"] == "light";
            folder = GameFolder.Find(settings["game"]);
            updater = new Updater(settings["updates"]);

            ApplyTheme();
            screen = new GameScreen(settings);
            ShowScreen();
            ShowPhoto(0, false);
            ShowFolder();
            RefreshAddresses();
            Idle();

            gameTimer.Tick += async (s, e) => await WatchGame();
            Loaded += async (s, e) =>
            {
                Updater.CleanUp();
                LookForUpdate();
                router = await Router.Find();
                RefreshAddresses();
            };
            // A VPN turned on after the launcher
            NetworkChange.NetworkAddressChanged += (s, e) => Dispatcher.BeginInvoke(new Action(RefreshAddresses));
            Closing += (s, e) => SaveSettings();
        }

        // ---- the window

        // 1280x720 units do not fit a laptop with a large scale
        void FitScreen()
        {
            var area = SystemParameters.WorkArea;
            var scale = Math.Min(1.0, Math.Min(area.Width / Width, area.Height / Height));
            Width *= scale;
            Height *= scale;
        }

        void OnDrag(object sender, MouseButtonEventArgs e)
        {
            if (e.ButtonState == MouseButtonState.Pressed)
                DragMove();
        }

        void OnMinimize(object sender, RoutedEventArgs e) => WindowState = WindowState.Minimized;
        void OnClose(object sender, RoutedEventArgs e) => Close();

        void OnTheme(object sender, RoutedEventArgs e)
        {
            light = !light;
            ApplyTheme();
            ShowPhoto(photo, true);
            SaveSettings();
        }

        void OnLanguage(object sender, RoutedEventArgs e)
        {
            Russian = !Russian;
            settings["language"] = Code;
            SaveSettings();
            ShowLanguage();
            ShowThemeName();
            ShowScreen();
            ShowPhotoNumber();
            ShowFolder();
            RefreshAddresses();
            // What is going on right now is told in the new language from its next step on
            if (game == null && !busy)
                Idle();
        }

        // What never changes but by the language
        void ShowLanguage()
        {
            LanguageButton.Content = Pick("English", "Русский");
            ScreenButton.ToolTip = Pick("Как откроется игра: в окне или на весь экран", "How the game opens: in a window or over the whole screen");
            SizeButton.ToolTip = Pick("Разрешение игры", "The game's resolution");
            AutomationProperties.SetName(MinimizeButton, Pick("Свернуть", "Minimize"));
            AutomationProperties.SetName(CloseButton, Pick("Закрыть", "Close"));
            AutomationProperties.SetName(PreviousButton, Pick("Предыдущий кадр", "Previous picture"));
            AutomationProperties.SetName(NextButton, Pick("Следующий кадр", "Next picture"));
            NickLabel.Content = Pick("Ваш ник", "Your nickname");
            AutomationProperties.SetName(Nick, Pick("Ваш ник", "Your nickname"));
            FolderButton.ToolTip = Pick("Выбрать другую папку с игрой", "Choose another folder with the game");
            HostHeading.Text = Pick("СОЗДАТЬ ИГРУ", "HOST A GAME");
            WalkMode.Content = Pick("Прогулка", "Walk");
            WalkMode.Tag = Pick("До 4 игроков", "Up to 4 players");
            StoryMode.Content = Pick("Сюжет", "Story");
            StoryMode.Tag = Pick("На двоих, скоро", "For two, soon");
            OtherAddress.Content = Pick("другой", "another");
            CopyButton.Content = Pick("Скопировать", "Copy");
            JoinHeading.Text = Pick("ВОЙТИ К ДРУГУ", "JOIN A FRIEND");
            HostAddressLabel.Content = Pick("Адрес хоста", "The host's address");
            AutomationProperties.SetName(HostAddressBox, Pick("Адрес хоста", "The host's address"));
            HostPasswordLabel.Content = JoinPasswordLabel.Content = Pick("Пароль", "Password");
            AutomationProperties.SetName(HostPassword, Pick("Пароль вашей игры", "Your game's password"));
            AutomationProperties.SetName(JoinPassword, Pick("Пароль игры друга", "Your friend's password"));
            HostPassword.Tag = Pick("Без пароля", "None");
            JoinPassword.Tag = Pick("Если есть", "If any");
            HostAddressBox.Tag = Pick("Например, 26.114.8.3", "For example, 26.114.8.3");
        }

        void ApplyTheme()
        {
            Application.Current.Resources.MergedDictionaries[1] = new ResourceDictionary
                { Source = new Uri(light ? "ThemeLight.xaml" : "ThemeDark.xaml", UriKind.Relative) };
            ShowThemeName();
        }

        void ShowThemeName()
        {
            ThemeButton.Content = light ? Pick("Тёмная тема", "Dark theme") : Pick("Светлая тема", "Light theme");
        }

        // ---- the game's screen

        void OnScreen(object sender, RoutedEventArgs e)
        {
            screen.Refresh();
            screen.Full = !screen.Full;
            ShowScreen();
            SaveSettings();
        }

        void OnSize(object sender, RoutedEventArgs e)
        {
            screen.Refresh();
            var menu = new ContextMenu { Style = (Style)FindResource("Menu"), PlacementTarget = SizeButton, Placement = PlacementMode.Bottom };
            foreach (var size in screen.Sizes)
            {
                var line = new MenuItem { Style = (Style)FindResource("MenuLine"), Header = GameScreen.Name(size), IsChecked = size == screen.Size };
                line.Click += (s, a) => { screen.Size = size; ShowScreen(); SaveSettings(); };
                menu.Items.Add(line);
            }
            menu.IsOpen = true;
        }

        void ShowScreen()
        {
            ScreenButton.Content = screen.Full ? Pick("Полный экран", "Full screen") : Pick("В окне", "Window");
            SizeButton.Content = GameScreen.Name(screen.Size) + "  \u25BE";
        }

        void OnPreviousPhoto(object sender, RoutedEventArgs e) => ShowPhoto(photo - 1, true);
        void OnNextPhoto(object sender, RoutedEventArgs e) => ShowPhoto(photo + 1, true);

        int PhotoCount => light ? DayPhotos : NightPhotos;

        void ShowPhotoNumber()
        {
            PhotoText.Text = Pick($"{photo + 1} из {PhotoCount}", $"{photo + 1} of {PhotoCount}");
        }

        void ShowPhoto(int index, bool fade)
        {
            photo = (index + PhotoCount) % PhotoCount;
            ShowPhotoNumber();
            BackPhoto.Source = FrontPhoto.Source;
            FrontPhoto.Source = new BitmapImage(new Uri($"pack://application:,,,/assets/{(light ? "day" : "night")}{photo + 1}.jpg"));
            fade &= SystemParameters.ClientAreaAnimation;
            FrontPhoto.BeginAnimation(OpacityProperty, fade ? new DoubleAnimation(0, 1, TimeSpan.FromSeconds(0.4)) : null);
        }

        void SaveSettings()
        {
            settings["nick"] = CleanNick(Nick.Text);
            settings["host"] = HostAddressBox.Text.Trim();
            settings["password"] = CleanNick(HostPassword.Text);
            settings["hostpassword"] = CleanNick(JoinPassword.Text);
            settings["theme"] = light ? "light" : "dark";
            settings.Save();
        }

        // ---- the game's folder

        void ShowFolder()
        {
            FolderButton.Content = folder ?? Pick("Игра не найдена, указать папку", "Game not found, choose its folder");
            ShowVersion();
        }

        void ShowVersion(string news = null)
        {
            if (news == null && GameFolder.Check(folder) == GameState.Ready && ModFiles.IsNeeded(folder))
                news = ModFiles.Installed(folder) == null ? Pick("мод поставится сам при запуске", "the mod installs itself at the start") : Pick("мод обновится сам при запуске",
                    "the mod updates itself at the start");
            VersionText.Text = Pick("Версия ", "Version ") + ModFiles.Version.ToString(3) + (news == null ? "" : ", " + news);
        }

        void OnChooseGame(object sender, RoutedEventArgs e) => ChooseGame();

        void ChooseGame()
        {
            var dialog = new OpenFileDialog { Title = Pick("Где стоит Mafia: выберите Game.exe",
                "Where Mafia is installed: choose Game.exe"), Filter = "Mafia (Game.exe)|Game.exe", InitialDirectory = folder };
            if (dialog.ShowDialog(this) != true)
                return;
            folder = Path.GetDirectoryName(dialog.FileName);
            settings["game"] = folder;
            SaveSettings();
            ShowFolder();
            if (game == null)
                Idle();
        }

        // Null: the game may start
        Problem CheckGame()
        {
            folder = GameFolder.Check(folder) == GameState.NotFound ? GameFolder.Find(settings["game"]) : folder;
            ShowFolder();
            switch (GameFolder.Check(folder))
            {
                case GameState.NotFound:
                    return new Problem(Pick("Игра не найдена", "Game not found"),
                        Pick("Не вижу Game.exe. Укажите папку, где стоит Mafia.",
                            "There is no Game.exe. Choose the folder where Mafia is installed."), true);
                case GameState.OtherVersion:
                    return new Problem(Pick("Не та версия игры", "Another version of the game"),
                        Pick("Мод работает только с Mafia 1.2 из Steam. Укажите её папку.",
                            "The mod works only with Mafia 1.2 from Steam. Choose its folder."), true);
                default:
                    return null;
            }
        }

        // ---- the mod and newer versions

        // Null: the mod is there, in our version or a newer one
        async Task<Problem> CheckMod(Button button)
        {
            if (!ModFiles.IsNeeded(folder))
                return null;
            busy = true;
            HostButton.IsEnabled = JoinButton.IsEnabled = false;
            button.Content = Pick("Ставим мод…", "Installing the mod…");
            var result = await ModFiles.Install(folder);
            busy = false;
            Idle();
            ShowFolder();
            switch (result)
            {
                case InstallResult.Done:
                    return null;
                case InstallResult.InUse:
                    return new Problem(Pick("Мод не обновился", "The mod was not updated"),
                        Pick("Его файлы заняты. Закройте игру и попробуйте ещё раз.", "Its files are in use. Close the game and try again."));
                case InstallResult.Denied:
                    return new Problem(Pick("Нет прав на папку игры", "No access to the game's folder"),
                        Pick("Windows не даёт записать туда мод. Попробуйте ещё раз и согласитесь на её вопрос.",
                            "Windows does not let the mod in. Try again and say yes when it asks."));
                case InstallResult.Vanished:
                    return new Problem(Pick("Файлы мода пропали", "The mod's files are gone"),
                        Pick("Похоже, их убрал антивирус. Добавьте папку игры в его исключения.",
                            "An antivirus has probably removed them. Add the game's folder to its exceptions."));
                default:
                    return new Problem(Pick("Мод не установился", "The mod was not installed"),
                        Pick("Не вышло записать его в папку игры. Проверьте, есть ли место на диске.",
                            "It could not be written to the game's folder. Check the free space on the disk."));
            }
        }

        bool looking;

        async void LookForUpdate()
        {
            if (looking || update != null)
                return;
            looking = true;
            var found = await updater.Check();
            if (found != null)
            {
                var name = found.Version.ToString(3);
                ShowVersion(Pick($"скачиваем {name}", $"downloading {name}"));
                update = await updater.Download(found, percent => ShowVersion(Pick($"скачиваем {name}: {percent}%",
                    $"downloading {name}: {percent}%")));
                ShowVersion(update == null ? Pick($"{name} не скачалась", $"{name} did not download") : Pick($"{name} встанет после игры",
                    $"{name} installs after the game"));
                await UpdateIfFree();
            }
            looking = false;
        }

        async Task UpdateIfFree()
        {
            if (update == null || game != null || busy)
                return;
            busy = true;
            HostButton.IsEnabled = JoinButton.IsEnabled = false;
            ShowVersion(Pick("обновляемся", "updating"));
            SaveSettings();
            if (await Updater.Apply(update))
            {
                Close();
                return;
            }
            // Not again until the next start: it would ask for the rights over and over
            update = null;
            busy = false;
            Idle();
            ShowVersion(Pick("обновиться не вышло", "the update failed"));
        }

        // ---- the address for friends

        FriendAddress Shown => addresses.Count > 0 ? addresses[addressIndex % addresses.Count] : null;

        void RefreshAddresses()
        {
            var chosen = settings["address"];
            addresses = FriendAddress.All(router);
            addressIndex = Math.Max(0, addresses.FindIndex(a => a.Key == chosen));
            ShowAddress(null);
        }

        void OnOtherAddress(object sender, RoutedEventArgs e)
        {
            ++addressIndex;
            settings["address"] = Shown.Key;
            SaveSettings();
            ShowAddress(null);
        }

        void ShowAddress(HostInfo info)
        {
            var name = Shown == null ? Pick("сети нет", "no network") : Shown.Name;
            AddressLabel.Text = info == null ? Pick($"Адрес для друзей ({name})", $"Address for friends ({name})") : Pick($"В игре {info.Players} из {info.MaxPlayers}. Адрес для друзей ({name})",
                $"{info.Players} of {info.MaxPlayers} playing. Address for friends ({name})");
            AddressText.Text = Shown?.Address ?? Pick("нет", "none");
            CopyButton.IsEnabled = Shown != null;
            OtherAddress.Visibility = addresses.Count > 1 && game == null ? Visibility.Visible : Visibility.Collapsed;
        }

        async void OnCopy(object sender, RoutedEventArgs e)
        {
            try
            {
                Clipboard.SetText(AddressText.Text);
                CopyButton.Content = Pick("Скопировано", "Copied");
            }
            catch (COMException)
            {
                CopyButton.Content = Pick("Не вышло", "Failed");  // another program holds the clipboard
            }
            await Task.Delay(1500);
            CopyButton.Content = Pick("Скопировать", "Copy");
        }

        // ---- messages

        class Problem
        {
            public readonly string Title, Text;
            public readonly bool Folder;
            public Problem(string title, string text, bool folder = false) { Title = title; Text = text; Folder = folder; }
        }

        void Idle()
        {
            wantsFolder = false;
            HostMessage.Visibility = Visibility.Collapsed;
            AddressPanel.Visibility = CopyButton.Visibility = Visibility.Visible;
            HostButton.Content = Pick("Запустить игру", "Start the game");
            JoinButton.Content = Pick("Подключиться", "Join");
            HostButton.IsEnabled = JoinButton.IsEnabled = true;
            JoinSays(null, Pick("Режим и место выбирает хост, город загрузится сам.",
                "The host chooses the mode and the place, the city loads by itself."), "Dim");
            ShowAddress(null);
        }

        void JoinSays(string title, string text, string color = "Text")
        {
            JoinMessageTitle.Text = title ?? "";
            JoinMessageTitle.Visibility = title == null ? Visibility.Collapsed : Visibility.Visible;
            JoinMessageTitle.SetResourceReference(TextBlock.ForegroundProperty, color == "Good" ? "Good" : "Bad");
            JoinMessageText.Text = text;
            JoinMessageText.SetResourceReference(TextBlock.ForegroundProperty, color == "Dim" ? "Dim" : "Text");
        }

        void HostSays(Problem problem)
        {
            Idle();
            HostMessageTitle.Text = problem.Title;
            HostMessageText.Text = problem.Text;
            HostMessage.Visibility = Visibility.Visible;
            AddressPanel.Visibility = CopyButton.Visibility = Visibility.Collapsed;
            wantsFolder = problem.Folder;
            if (wantsFolder)
                HostButton.Content = Pick("Указать папку", "Choose the folder");
        }

        void JoinSays(Problem problem)
        {
            Idle();
            JoinSays(problem.Title, problem.Text);
            wantsFolder = problem.Folder;
            if (wantsFolder)
                JoinButton.Content = Pick("Указать папку", "Choose the folder");
        }

        void OnTyped(object sender, TextChangedEventArgs e)
        {
            if (IsLoaded && game == null && !busy)
                Idle();
        }

        // ---- host

        async void OnHost(object sender, RoutedEventArgs e)
        {
            if (game != null)
            {
                CloseGame();
                return;
            }
            if (wantsFolder)
            {
                ChooseGame();
                return;
            }
            var problem = CheckNick() ?? CheckGame() ?? CheckPort();
            if (problem != null)
            {
                HostSays(problem);
                return;
            }
            problem = await CheckMod(HostButton);
            if (problem != null)
            {
                HostSays(problem);
                return;
            }

            Idle();
            SaveSettings();
            busy = true;
            HostButton.IsEnabled = JoinButton.IsEnabled = false;
            var portClosed = Shown != null && Shown.ThroughRouter && !await router.Open(HostQuery.DefaultPort);
            busy = false;
            if (portClosed)
            {
                router = null;
                RefreshAddresses();
                HostSays(new Problem(Pick("Роутер не открыл порт", "The router did not open the port"),
                    Pick("Из интернета к вам не войти. Поставьте всем Radmin VPN: его адрес появится здесь сам.",
                        "Nobody can join from the internet. Install Radmin VPN, all of you: its address appears here by itself.")));
                return;
            }
            problem = StartGame($"-coop host -mode walk -port {HostQuery.DefaultPort} -nick \"{CleanNick(Nick.Text)}\"{Password(HostPassword)} -autostart menu", true);
            if (problem != null)
                HostSays(problem);
        }

        Problem CheckNick()
        {
            return CleanNick(Nick.Text) == "" ? new Problem(Pick("Нужен ник", "A nickname is needed"),
                Pick("Впишите имя, под которым вас увидят друзья.", "Type the name your friends will see.")) : null;
        }

        static Problem CheckPort()
        {
            try
            {
                using (new UdpClient(new IPEndPoint(IPAddress.Any, HostQuery.DefaultPort)))
                    return null;
            }
            catch (SocketException)
            {
                return new Problem(Pick("Порт занят", "The port is taken"), Pick($"Порт {HostQuery.DefaultPort} уже занят: игра с хостом, похоже, запущена.",
                    $"Port {HostQuery.DefaultPort} is in use: a host's game is probably running."));
            }
        }

        // It goes between quotes on the command line, and the mod keeps 47 bytes of it
        static string CleanNick(string nick)
        {
            var clean = new string(nick.Where(c => !char.IsControl(c) && c != '"' && c != '\\').ToArray()).Trim();
            return clean.Length > 20 ? clean.Substring(0, 20) : clean;
        }

        static string Password(TextBox box)
        {
            var password = CleanNick(box.Text);
            return password == "" ? "" : $" -password \"{password}\"";
        }

        // ---- client

        async void OnJoin(object sender, RoutedEventArgs e)
        {
            if (game != null)
            {
                CloseGame();
                return;
            }
            if (waiting)
            {
                waiting = false;  // the loop below sees it
                JoinButton.IsEnabled = false;
                return;
            }
            if (wantsFolder)
            {
                ChooseGame();
                return;
            }
            string host = null;
            var port = 0;
            var problem = CheckNick() ?? CheckAddress(out host, out port) ?? CheckGame();
            if (problem != null)
            {
                JoinSays(problem);
                return;
            }
            problem = await CheckMod(JoinButton);
            if (problem != null)
            {
                JoinSays(problem);
                return;
            }

            Idle();
            SaveSettings();
            busy = true;
            HostButton.IsEnabled = JoinButton.IsEnabled = false;
            JoinButton.Content = Pick("Ищем хоста…", "Looking for the host…");
            JoinSays(null, Pick("Стучимся по адресу ", "Trying ") + HostAddressBox.Text.Trim());
            var password = CleanNick(JoinPassword.Text);
            var info = await HostQuery.Ask(host, port, AskMs, password);
            waiting = CheckHost(info) == null && info.Place == "";
            var waited = waiting;
            if (waiting)
            {
                JoinSays(Pick("Хост выбирает прогулку", "The host is choosing a walk"),
                    Pick($"{info.Nick} ещё в меню. Игра запустится сама, как только он выберет карту.",
                        $"{info.Nick} is still in the menu. The game starts by itself once the map is chosen."), "Good");
                JoinButton.Content = Pick("Не ждать", "Do not wait");
                JoinButton.IsEnabled = true;
            }
            while (waiting && CheckHost(info) == null && info.Place == "")
            {
                await Task.Delay(1000);
                if (waiting)
                    info = await HostQuery.Ask(host, port, AskMs, password);
            }
            busy = false;
            if (waited && !waiting)
            {
                Idle();
                return;
            }
            waiting = false;

            if (info != null && info.Version > HostQuery.Protocol)
                LookForUpdate();
            problem = CheckHost(info)
                ?? StartGame($"-coop client -connect {host} -port {port} -nick \"{CleanNick(Nick.Text)}\"{Password(JoinPassword)} -autostart host", false);
            if (problem != null)
                JoinSays(problem);
            else
            {
                var mode = info.Story ? Pick("сюжет", "story") : Pick("прогулка", "walk");
                JoinSays(Pick("Хост найден", "Host found"), Pick($"{info.Nick}, {mode}, {info.Players} из {info.MaxPlayers}. Запускаем игру.",
                    $"{info.Nick}, {mode}, {info.Players} of {info.MaxPlayers}. Starting the game."), "Good");
            }
        }

        Problem CheckAddress(out string host, out int port)
        {
            port = HostQuery.DefaultPort;
            host = null;
            var text = HostAddressBox.Text.Trim();
            if (text == "")
                return new Problem(Pick("Нужен адрес", "An address is needed"),
                    Pick("Попросите его у хоста: он виден в его лаунчере.", "Ask the host: the launcher there shows it."));
            var match = Regex.Match(text, @"^([A-Za-z0-9](?:[A-Za-z0-9.\-]*[A-Za-z0-9])?)(?::(\d{1,5}))?$");
            if (!match.Success || (match.Groups[2].Success && (!int.TryParse(match.Groups[2].Value, out port) || port < 1 || port > 65535)))
                return new Problem(Pick("Адрес с ошибкой", "The address is wrong"),
                    Pick("Он выглядит так: 26.114.8.3", "It looks like this: 26.114.8.3"));
            host = match.Groups[1].Value;
            return null;
        }

        Problem CheckHost(HostInfo info)
        {
            if (info == null)
                return new Problem(Pick("Хост не найден", "Host not found"),
                    Pick("По этому адресу никто не отвечает. Проверьте адрес и запущена ли у хоста игра.",
                        "Nobody answers there. Check the address and that the host's game is running."));
            if (info.Version > HostQuery.Protocol)
                return new Problem(Pick("Разные версии мода", "Different versions of the mod"), updater.Enabled ? Pick("У хоста мод новее. Подождите минуту: лаунчер ищет обновление.",
                    "The host has a newer mod. Wait a minute: the launcher is looking for an update.")
                    : Pick("У хоста мод новее. Попросите у него новый лаунчер.", "The host has a newer mod. Ask the host for the new launcher."));
            if (info.Version < HostQuery.Protocol)
                return new Problem(Pick("Разные версии мода", "Different versions of the mod"),
                    Pick("У вас мод новее, чем у хоста. Ему надо перезапустить свой лаунчер.",
                        "Yours is newer than the host's. The host has to restart the launcher."));
            if (info.Locked)
                return CleanNick(JoinPassword.Text) == ""
                    ? new Problem(Pick("Нужен пароль", "A password is needed"), Pick("Эта игра с паролем. Спросите его у хоста.", "This game has a password. Ask the host for it."))
                    : new Problem(Pick("Пароль не подошёл", "Wrong password"), Pick("У хоста он другой: проверьте раскладку и большие буквы.", "The host has another one: check the layout and the capitals."));
            if (info.Players >= info.MaxPlayers)
                return new Problem(Pick("Мест нет", "No room"), Pick($"В игре уже {info.Players} из {info.MaxPlayers}. Подождите, пока кто-нибудь выйдет.",
                    $"{info.Players} of {info.MaxPlayers} are playing already. Wait until somebody leaves."));
            return null;
        }

        // ---- the running game

        Problem StartGame(string arguments, bool host)
        {
            screen.Refresh();
            ShowScreen();
            try
            {
                game = Process.Start(new ProcessStartInfo(GameFolder.Exe(folder), $"{arguments} -lang {Code} {screen.Arguments}") { WorkingDirectory = folder, UseShellExecute = true });
            }
            catch (Win32Exception e)
            {
                return new Problem(Pick("Игра не запустилась", "The game did not start"), e.Message);
            }
            hosting = host;
            (host ? HostButton : JoinButton).Content = Pick("Игра запускается…", "The game is starting…");
            HostButton.IsEnabled = JoinButton.IsEnabled = false;
            ShowAddress(null);
            gameTimer.Start();
            AllowClosing(game);
            return null;
        }

        // Not under a second click on "start"
        async void AllowClosing(Process started)
        {
            await Task.Delay(4000);
            if (game != started)
                return;
            var button = hosting ? HostButton : JoinButton;
            button.Content = Pick("Закрыть игру", "Close the game");
            button.IsEnabled = true;
        }

        async void CloseGame()
        {
            var closing = game;
            (hosting ? HostButton : JoinButton).IsEnabled = false;
            try
            {
                closing.CloseMainWindow();
                for (var i = 0; i < 15 && !closing.HasExited; ++i)
                    await Task.Delay(200);
                if (!closing.HasExited)
                    closing.Kill();
            }
            catch (Exception e) when (e is InvalidOperationException || e is Win32Exception)
            {
                // It has just closed by itself
            }
            await WatchGame();
        }

        async Task WatchGame()
        {
            var watched = game;
            if (watched == null)
                return;
            if (watched.HasExited)
            {
                gameTimer.Stop();
                game = null;
                Idle();
                if (router != null)
                    await router.Close();
                await UpdateIfFree();
                return;
            }
            if (!hosting)
                return;
            var info = await HostQuery.Ask("127.0.0.1", HostQuery.DefaultPort, 900);
            if (game == watched && info != null)
                ShowAddress(info);
        }
    }
}
