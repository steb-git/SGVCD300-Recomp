#if BYOD
// Bring-your-own-disc edition (byod\build.cmd builds it with BYOD defined).
// The app ships with no games and no disc pictures. On first start it asks for the player's own dump of the
// Super Game VCD 300 disc (.cue/.bin with raw 2,352-byte sectors, or an .iso: games only, the app then draws
// its own menu pages because an .iso cannot hold the disc's menu pictures), copies the 300 games and 30 menu pages out
// of it into one compressed file in %LOCALAPPDATA%\SGVCD300\BYOD\disc.pak, checks every file against a
// known-good disc, and plays from that copy afterwards.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Windows.ApplicationModel.DataTransfer;
using Windows.Storage;

namespace SGVCD300
{
    public sealed partial class MainWindow
    {
        private bool _noDisc = true;          // no imported disc open: the game loop does not run
        private bool _importing;
        private Grid _welcome = null!;
        private Button _chooseButton = null!, _playButton = null!, _cancelButton = null!;
        private ProgressBar _progress = null!;
        private TextBlock _progressText = null!;
        private InfoBar _result = null!;
        private LogView _importLog = null!;

        /// --library <file> (tests) or %LOCALAPPDATA%\SGVCD300\BYOD\disc.pak
        private static string LibraryPath
        {
            get
            {
                string[] a = Environment.GetCommandLineArgs();
                int i = Array.IndexOf(a, "--library");
                if (i >= 0 && i + 1 < a.Length) return Path.GetFullPath(a[i + 1]);
                return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "SGVCD300", "BYOD", "disc.pak");
            }
        }

        /// called from the constructor after the engine started
        private void ByodInit()
        {
            BuildWelcome();
            AddDiscMenuItem();
            _libraryOpen = _engineOk && File.Exists(LibraryPath) && Engine.eng_open_library(LibraryPath) == 0;
            if (_libraryOpen) ShowWelcome(false);
            else ShowWelcome(true);
        }

        private void ShowWelcome(bool show)
        {
            _noDisc = show;
            _welcome.Visibility = show ? Visibility.Visible : Visibility.Collapsed;
            ScreenFrame.Visibility = show ? Visibility.Collapsed : Visibility.Visible;
            _cancelButton.Visibility = show && HasLibrary ? Visibility.Visible : Visibility.Collapsed;
            if (show)
            {
                TitleText.Text = "SGVCD300 Recompiled  ·  Add your disc";
                StatusText.Text = HasLibrary ? "Choose another dump, or Cancel to keep the current disc." : "No disc yet: add your own dump of the disc to play.";
            }
            else
            {
                UpdateGameItems();
                StatusText.Text = Engine.Status;
                Screen?.Focus(FocusState.Programmatic);
            }
            HomeItem.IsEnabled = !show && Engine.eng_in_game() != 0;
            ResetItem.IsEnabled = HomeItem.IsEnabled;
        }

        private bool _libraryOpen;
        private bool HasLibrary => _libraryOpen;

        // ---------- the "Add your disc" screen ----------
        private void BuildWelcome()
        {
            var col = new StackPanel { Spacing = 14, MaxWidth = 540, Padding = new Thickness(32), VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Center };
            col.Children.Add(new FontIcon { Glyph = "", FontSize = 56, Foreground = Res("AccentTextFillColorPrimaryBrush"), HorizontalAlignment = HorizontalAlignment.Left });
            col.Children.Add(new TextBlock { Text = "Add your Super Game VCD 300 disc", Style = (Style)Application.Current.Resources["SubtitleTextBlockStyle"], TextWrapping = TextWrapping.Wrap });
            col.Children.Add(new TextBlock
            {
                Text = "This edition comes without any games or disc pictures. Choose the .cue file (or the .bin or .iso) of your own dump of the disc. " +
                       "The 300 games and the 30 menu pages are copied from it to this PC (about 16 MB) and checked against a known-good disc.",
                TextWrapping = TextWrapping.Wrap, Foreground = Res("TextFillColorSecondaryBrush"),
            });
            var buttons = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
            _chooseButton = new Button { Style = (Style)Application.Current.Resources["AccentButtonStyle"] };
            var cb = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
            cb.Children.Add(new FontIcon { Glyph = "", FontSize = 16 });
            cb.Children.Add(new TextBlock { Text = "Choose disc image..." });
            _chooseButton.Content = cb;
            _chooseButton.Click += async (s, e) => await PickAndImport();
            _playButton = new Button { Content = "Start playing", Style = (Style)Application.Current.Resources["AccentButtonStyle"], Visibility = Visibility.Collapsed };
            _playButton.Click += (s, e) => ShowWelcome(false);
            _cancelButton = new Button { Content = "Cancel", Visibility = Visibility.Collapsed };
            _cancelButton.Click += (s, e) => { if (!_importing && HasLibrary) ShowWelcome(false); };
            buttons.Children.Add(_chooseButton); buttons.Children.Add(_playButton); buttons.Children.Add(_cancelButton);
            col.Children.Add(buttons);
            col.Children.Add(new TextBlock
            {
                Text = "You can also drop the file here. Best is a complete rip (BIN/CUE, 2,352-byte sectors). An .iso works for all the games, " +
                       "but it cannot hold the disc's menu pictures, so the app then draws its own game menu.",
                FontSize = 12, TextWrapping = TextWrapping.Wrap, Foreground = Res("TextFillColorTertiaryBrush"),
            });
            _progress = new ProgressBar { Maximum = 100, Visibility = Visibility.Collapsed };
            _progressText = new TextBlock { FontSize = 12, Foreground = Res("TextFillColorSecondaryBrush"), Visibility = Visibility.Collapsed };
            col.Children.Add(_progress); col.Children.Add(_progressText);
            _result = new InfoBar { IsClosable = false, IsOpen = false };
            col.Children.Add(_result);
            _importLog = MakeLogView(false);
            _importLog.Root.Visibility = Visibility.Collapsed;   // shown once an import starts
            col.Children.Add(_importLog.Root);

            _welcome = new Grid
            {
                Margin = new Thickness(8, 0, 8, 0), CornerRadius = new CornerRadius(8), AllowDrop = true,
                Background = Res("LayerFillColorDefaultBrush"), BorderBrush = Res("CardStrokeColorDefaultBrush"), BorderThickness = new Thickness(1),
            };
            _welcome.Children.Add(new ScrollViewer { Content = col, VerticalScrollBarVisibility = ScrollBarVisibility.Auto });
            _welcome.DragOver += (s, e) =>
            {
                if (!_importing && e.DataView.Contains(StandardDataFormats.StorageItems)) e.AcceptedOperation = DataPackageOperation.Copy;
            };
            _welcome.Drop += async (s, e) =>
            {
                if (_importing || !e.DataView.Contains(StandardDataFormats.StorageItems)) return;
                var items = await e.DataView.GetStorageItemsAsync();
                var file = items.OfType<StorageFile>().FirstOrDefault();
                if (file != null && !string.IsNullOrEmpty(file.Path)) await Import(file.Path);
            };
            Grid.SetRow(_welcome, 1);
            Root.Children.Add(_welcome);
        }

        private async Task PickAndImport()
        {
            if (_importing) return;
            var picker = new Windows.Storage.Pickers.FileOpenPicker();
            WinRT.Interop.InitializeWithWindow.Initialize(picker, WinRT.Interop.WindowNative.GetWindowHandle(this));
            picker.FileTypeFilter.Add(".cue");
            picker.FileTypeFilter.Add(".bin");
            picker.FileTypeFilter.Add(".iso");
            StorageFile? file = null;
            try { file = await picker.PickSingleFileAsync(); } catch (Exception) { }
            if (file != null) await Import(file.Path);
        }

        /// copies the games and pictures out of the dump, then opens the copy. Returns true when a disc is open.
        private async Task<bool> Import(string source)
        {
            _importing = true;
            _chooseButton.IsEnabled = false; _cancelButton.IsEnabled = false;
            _playButton.Visibility = Visibility.Collapsed;
            _result.IsOpen = false;
            _importLog.Full = ""; _importLog.Refresh(false); _importLog.Root.Visibility = Visibility.Visible;
            _progress.Value = 0; _progress.Visibility = Visibility.Visible; _progressText.Visibility = Visibility.Visible;
            _progressText.Text = "Reading " + Path.GetFileName(source) + " ...";
            if (_libraryOpen) { Engine.eng_close_library(); _libraryOpen = false; }

            string library = LibraryPath;
            var work = Task.Run(() => Engine.eng_import(source, library));
            while (!work.IsCompleted)
            {
                Engine.eng_import_progress(out int done, out int total);
                _progress.Value = total > 0 ? done * 100.0 / total : 0;
                _progressText.Text = done < 300 ? $"Games: {done} of 300" : done < 330 ? $"Menu pictures: {done - 300} of 30, then compressing and saving"
                                   : done < total ? $"Recompiling the games for this PC: {done - 330} of 300" : "Finishing ...";
                string lg = Engine.ImportLog;
                if (lg.Length != _importLog.Full.Length) { _importLog.Full = lg; _importLog.Refresh(true); }
                await Task.Delay(100);
            }
            int r = await work;
            _importLog.Full = Engine.ImportLog; _importLog.Refresh(true);
            var res = Engine.LastImport();
            _progress.Visibility = Visibility.Collapsed; _progressText.Visibility = Visibility.Collapsed;

            bool open = File.Exists(library) && Engine.eng_open_library(library) == 0;
            _libraryOpen = open;
            if (r != 0 || !open)
            {
                Show(InfoBarSeverity.Error, "That file could not be used", r != 0 ? res.Error : "The imported disc could not be opened.");
                if (!open && File.Exists(library) && Engine.eng_open_library(library) == 0) _libraryOpen = true;   // keep an earlier disc
            }
            else
            {
                int differ = (res.GamesFound - res.GamesMatch) + (res.PagesFound - res.PagesMatch);
                int missing = (300 - res.GamesFound) + (res.IsIso ? 0 : 30 - res.PagesFound);
                if (res.IsIso)
                {
                    // checked first: an .iso is never a complete rip of this disc (no Form 2 sectors, so no menu pictures)
                    bool gamesOk = res.HaveReference && res.GamesMatch == 300 && res.GamesPlayable == 300;
                    Show(InfoBarSeverity.Warning, "This is not a complete rip of the disc",
                         (gamesOk ? "All 300 games were found and match the known-good disc. "
                                  : $"{res.GamesPlayable} of 300 games could be read" + (res.HaveReference ? $"; {differ} differ from the known-good disc and {missing} are missing. " : ". ")) +
                         "But an .iso file only keeps part of each CD sector, and the disc's 30 menu pictures are stored in the part it leaves out, " +
                         "so they are not in this file. The app draws its own game menu instead. " +
                         "For the disc's own menu, import a complete rip (BIN/CUE, 2,352-byte sectors) later with Game > Disc...");
                }
                else if (res.HaveReference && differ == 0 && missing == 0 && res.GamesPlayable == 300 && res.PagesDecoded == 30)
                    Show(InfoBarSeverity.Success, "Your disc is ready", "All 300 games and 30 menu pages match the known-good disc.");
                else
                    Show(InfoBarSeverity.Warning, "Your disc is ready, with differences",
                         $"{res.GamesPlayable} of 300 games and {res.PagesDecoded} of 30 menu pages could be read. " +
                         (res.HaveReference ? $"{differ} file(s) differ from the known-good disc and {missing} are missing (another pressing, or a damaged dump). They are kept and tried anyway." : "") +
                         (res.Differ.Length > 0 ? "\n" + res.Differ : ""));
                int recompiled = Engine.eng_import_recompiled(out int recompFailed);
                _result.Message += recompiled > 0
                    ? $"\n{recompiled} games were recompiled into native code for this PC" + (recompFailed > 0 ? $" ({recompFailed} could not be: {Engine.RecompError}; they run on the built-in emulator)." : ".")
                    : $"\nThe games could not be recompiled on this PC ({Engine.RecompError}); they run on the built-in emulator.";
                _playButton.Visibility = Visibility.Visible;
            }
            _chooseButton.IsEnabled = true; _cancelButton.IsEnabled = true;
            _cancelButton.Visibility = _libraryOpen && _playButton.Visibility != Visibility.Visible ? Visibility.Visible : Visibility.Collapsed;
            _importing = false;
            return open;
        }

        private void Show(InfoBarSeverity sev, string title, string message)
        {
            _result.Severity = sev; _result.Title = title; _result.Message = message; _result.IsOpen = true;
        }

        // ---------- import log: Simple (the steps) or Detailed (every file, every recompiled game) ----------
        private static bool _logDetailed;   // the dropdown's choice, shared by both log views
        private static string ImportLogPath => Path.Combine(Path.GetDirectoryName(LibraryPath)!, "import.log");

        /// detail lines are "[  1.23 s]   text" (two more spaces after the time); the simple view leaves them out
        private static string FilterLog(string full, bool detailed)
        {
            if (detailed) return full.TrimEnd('\n');
            var lines = full.Split('\n').Where(l => l.Length > 0 && !(l.Length > 13 && l[0] == '[' && l.IndexOf("] ", StringComparison.Ordinal) is int i && i > 0 && l.Length > i + 3 && l[i + 2] == ' ' && l[i + 3] == ' '));
            return string.Join("\n", lines);
        }

        private sealed class LogView
        {
            public Expander Root = null!;
            public TextBlock Text = null!;
            public ScrollViewer Scroll = null!;
            public string Full = "";
            public void Refresh(bool follow)
            {
                bool atEnd = Scroll.VerticalOffset >= Scroll.ScrollableHeight - 4;
                Text.Text = Full.Length == 0 ? "(nothing logged yet)" : FilterLog(Full, _logDetailed);
                if (follow && atEnd) { Scroll.UpdateLayout(); Scroll.ChangeView(null, Scroll.ScrollableHeight, null, true); }
            }
        }

        private LogView MakeLogView(bool expanded)
        {
            var v = new LogView();
            var mode = new ComboBox { Width = 130 };
            mode.Items.Add("Simple"); mode.Items.Add("Detailed");
            mode.SelectedIndex = _logDetailed ? 1 : 0;
            ToolTipService.SetToolTip(mode, "Simple: the steps and results. Detailed: every file read and checked, and every game recompiled.");
            mode.SelectionChanged += (s, e) => { _logDetailed = mode.SelectedIndex == 1; v.Refresh(false); };
            var copy = new Button { Content = "Copy" };
            copy.Click += (s, e) =>
            {
                var dp = new DataPackage(); dp.SetText(FilterLog(v.Full, _logDetailed).Replace("\n", "\r\n"));
                Clipboard.SetContent(dp);
            };
            var save = new Button { Content = "Save..." };
            save.Click += async (s, e) =>
            {
                var picker = new Windows.Storage.Pickers.FileSavePicker { SuggestedFileName = "SGVCD300 import log" };
                WinRT.Interop.InitializeWithWindow.Initialize(picker, WinRT.Interop.WindowNative.GetWindowHandle(this));
                picker.FileTypeChoices.Add("Text file", new List<string> { ".txt" });
                StorageFile? f = null;
                try { f = await picker.PickSaveFileAsync(); } catch (Exception) { }
                if (f != null) try { await FileIO.WriteTextAsync(f, FilterLog(v.Full, _logDetailed).Replace("\n", "\r\n")); } catch (Exception) { }
            };
            var bar = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
            bar.Children.Add(new TextBlock { Text = "Show", VerticalAlignment = VerticalAlignment.Center, Foreground = Res("TextFillColorSecondaryBrush") });
            bar.Children.Add(mode); bar.Children.Add(copy); bar.Children.Add(save);
            // console look: black background, light grey text, in light and dark theme alike
            v.Text = new TextBlock
            {
                FontFamily = new FontFamily("Cascadia Mono, Consolas"), FontSize = 12, IsTextSelectionEnabled = true, TextWrapping = TextWrapping.NoWrap,
                Foreground = new SolidColorBrush(Windows.UI.Color.FromArgb(255, 0xCC, 0xCC, 0xCC)),
            };
            v.Scroll = new ScrollViewer
            {
                Content = v.Text, MaxHeight = 260, HorizontalScrollBarVisibility = ScrollBarVisibility.Auto, VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
                HorizontalScrollMode = ScrollMode.Auto, Padding = new Thickness(8), CornerRadius = new CornerRadius(4),
                Background = new SolidColorBrush(Microsoft.UI.Colors.Black),
                RequestedTheme = ElementTheme.Dark,   // scroll bars and text selection drawn for a dark background
            };
            var body = new StackPanel { Spacing = 8 };
            body.Children.Add(bar); body.Children.Add(v.Scroll);
            v.Root = new Expander
            {
                Header = "Import log", Content = body, IsExpanded = expanded,
                HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Stretch,
            };
            v.Refresh(false);
            return v;
        }

        // ---------- Game > Disc... ----------
        private void AddDiscMenuItem()
        {
            if (Menu.Items.Count == 0 || Menu.Items[0] is not MenuBarItem game) return;
            var item = new MenuFlyoutItem { Text = "Disc...", Icon = new FontIcon { Glyph = "" } };
            item.Click += Disc_Click;
            int exit = game.Items.Count - 1;   // before Exit
            game.Items.Insert(exit, item);
            game.Items.Insert(exit + 1, new MenuFlyoutSeparator());
        }

        private async void Disc_Click(object sender, RoutedEventArgs e)
        {
            if (_noDisc) return;
            var info = Engine.LibraryInfo();
            string Get(string k) => info.TryGetValue(k, out var v) ? v : "?";
            var body = new StackPanel { Spacing = 6, MinWidth = 380 };
            void Row(string label, string value)
            {
                var g = new Grid { ColumnSpacing = 12 };
                g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(140) });
                g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                g.Children.Add(new TextBlock { Text = label, Foreground = Res("TextFillColorSecondaryBrush") });
                var v = new TextBlock { Text = value, TextWrapping = TextWrapping.Wrap, IsTextSelectionEnabled = true };
                Grid.SetColumn(v, 1); g.Children.Add(v);
                body.Children.Add(g);
            }
            Row("Imported from", Get("image"));
            Row("Imported on", Get("imported"));
            Row("Games", $"{Get("games_playable")} of 300 readable, {Get("games_match")} match the known-good disc");
            if (Get("iso") == "1") Row("Menu pages", "Not in this image: it is an .iso, not a complete rip. The menu shown is drawn by the app.");
            else Row("Menu pages", $"{Get("pages_decoded")} of 30 readable, {Get("pages_match")} match");
            if (Get("differ") is string d && d.Length > 0 && d != "?") Row("Differences", d);
            Row("Kept at", LibraryPath);
            {   // the log of the import that made this copy (import.log next to it)
                var lv = MakeLogView(false);
                try { lv.Full = File.Exists(ImportLogPath) ? File.ReadAllText(ImportLogPath).Replace("\r\n", "\n") : ""; } catch (Exception) { }
                if (lv.Full.Length == 0) lv.Full = "No log was kept for this disc (it was imported by an earlier version).";
                lv.Refresh(false);
                lv.Root.Margin = new Thickness(0, 8, 0, 0);
                body.Children.Add(lv.Root);
            }
            Engine.eng_pause_audio(1);
            var dlg = new ContentDialog
            {
                Title = "Your disc", Content = body, XamlRoot = Content.XamlRoot,
                PrimaryButtonText = "Import a different dump...", SecondaryButtonText = "Remove from this PC", CloseButtonText = "Close",
                DefaultButton = ContentDialogButton.Close,
            };
            ContentDialogResult r = ContentDialogResult.None;
            try { r = await dlg.ShowAsync(); } catch (Exception) { }
            Engine.eng_pause_audio(0);
            if (r == ContentDialogResult.Primary) { _result.IsOpen = false; _importLog.Root.Visibility = Visibility.Collapsed; _playButton.Visibility = Visibility.Collapsed; ShowWelcome(true); }
            else if (r == ContentDialogResult.Secondary)
            {
                Engine.eng_close_library(); _libraryOpen = false;
                try { File.Delete(LibraryPath); } catch (Exception) { }
                // the games recompiled for this PC, and what they learned while playing
                try { Directory.Delete(Path.Combine(Path.GetDirectoryName(LibraryPath)!, "native"), true); } catch (Exception) { }
                try { File.Delete(ImportLogPath); } catch (Exception) { }
                _importLog.Root.Visibility = Visibility.Collapsed;
                _result.IsOpen = false; _playButton.Visibility = Visibility.Collapsed;
                ShowWelcome(true);
            }
            else AfterMenu();
        }

        // ---------- self-test: --selftest <dir> --library <file> [--import <cue|bin>] ----------
        private async Task ByodSelfTest(List<string> log)
        {
            log.Add($"edition: Recompiled (bring your own disc); library {LibraryPath}; disc open at start: {!_noDisc}; welcome shown: {_welcome.Visibility == Visibility.Visible}");
            string[] a = Environment.GetCommandLineArgs();
            int i = Array.IndexOf(a, "--import");
            if (i >= 0 && i + 1 < a.Length)
            {
                var t0 = DateTime.Now;
                bool ok = await Import(Path.GetFullPath(a[i + 1]));
                var res = Engine.LastImport();
                log.Add($"import {(ok ? "ok" : "FAILED")} in {(DateTime.Now - t0).TotalSeconds:F1} s: games {res.GamesFound}/{res.GamesMatch}/{res.GamesPlayable}, pages {res.PagesFound}/{res.PagesMatch}/{res.PagesDecoded}, error \"{res.Error}\"");
                log.Add($"result shown: [{_result.Severity}] {_result.Title}: {_result.Message}");
                string full = _importLog.Full, simple = FilterLog(full, false), detailed = FilterLog(full, true);
                File.WriteAllText(Path.Combine(_selfTestDir!, "import_log_simple.txt"), simple);
                File.WriteAllText(Path.Combine(_selfTestDir!, "import_log_detailed.txt"), detailed);
                log.Add($"import log: {simple.Split('\n').Length} simple lines, {detailed.Split('\n').Length} detailed lines, " +
                        $"log view visible {_importLog.Root.Visibility == Visibility.Visible}, import.log saved {File.Exists(ImportLogPath)}");
                if (ok) ShowWelcome(false);
            }
            log.Add($"after: disc open {!_noDisc}, welcome shown {_welcome.Visibility == Visibility.Visible}, status: {Engine.Status}");
            var info = Engine.LibraryInfo();
            log.Add("library info: " + string.Join(", ", info.Select(kv => kv.Key + "=" + kv.Value)));
        }
    }
}
#endif
