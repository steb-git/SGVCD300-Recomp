// WinUI extras: the Controls dialog, and the easter egg (press the title-bar icon 10 times: crine.png falls
// like snow over the picture for 5 seconds, then a "IM CRINE BRU" popup).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;

namespace SGVCD300
{
    public sealed partial class MainWindow
    {
        // ---------- Controls > Show controls ----------
        private static Border Keycap(string text, bool round = false)
        {
            return new Border
            {
                Child = new TextBlock { Text = text, FontSize = 12, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center },
                MinWidth = 26, Padding = new Thickness(7, 2, 7, 3), CornerRadius = new CornerRadius(round ? 11 : 4),
                BorderThickness = new Thickness(1, 1, 1, 2),
                BorderBrush = Res("ControlStrokeColorDefaultBrush"), Background = Res("ControlFillColorDefaultBrush"),
                VerticalAlignment = VerticalAlignment.Center,
            };
        }

        /// keys like "Enter", "+", "Right Shift", "or", "F11": words "+" and "or" become plain text between keycaps
        private static StackPanel Keys(bool round, params string[] parts)
        {
            var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 5, VerticalAlignment = VerticalAlignment.Center };
            foreach (var p in parts)
            {
                if (p == "+" || p == "or" || p == "-")
                    row.Children.Add(new TextBlock { Text = p == "-" ? "—" : p, FontSize = 12, VerticalAlignment = VerticalAlignment.Center, Foreground = Res("TextFillColorTertiaryBrush") });
                else if (p.StartsWith("~"))
                    row.Children.Add(new TextBlock { Text = p[1..], FontSize = 12, VerticalAlignment = VerticalAlignment.Center, Foreground = Res("TextFillColorSecondaryBrush") });
                else row.Children.Add(Keycap(p, round));
            }
            return row;
        }

        /// one card with a table: action | keyboard | controller
        private static Border ControlsTable(string? header, (string action, StackPanel kb, StackPanel pad)[] rows)
        {
            var g = new Grid { ColumnSpacing = 16, RowSpacing = 0 };
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(150) });
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            int r = 0;
            void Add(UIElement e, int row, int col) { Grid.SetRow((FrameworkElement)e, row); Grid.SetColumn((FrameworkElement)e, col); g.Children.Add(e); }
            if (header != null)
            {
                g.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
                TextBlock H(string t) => new TextBlock { Text = t, FontSize = 12, FontWeight = FontWeights.SemiBold, Foreground = Res("TextFillColorSecondaryBrush"), Margin = new Thickness(0, 0, 0, 6) };
                Add(H(header), r, 0);
                var kh = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
                kh.Children.Add(new FontIcon { Glyph = "", FontSize = 13, Foreground = Res("TextFillColorSecondaryBrush") });
                kh.Children.Add(H("Keyboard"));
                Add(kh, r, 1);
                var ph = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
                ph.Children.Add(new FontIcon { Glyph = "", FontSize = 13, Foreground = Res("TextFillColorSecondaryBrush") });
                ph.Children.Add(H("Controller"));
                Add(ph, r, 2);
                r++;
            }
            foreach (var (action, kb, pad) in rows)
            {
                g.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
                var line = new Border { BorderThickness = new Thickness(0, 1, 0, 0), BorderBrush = Res("DividerStrokeColorDefaultBrush"), Margin = new Thickness(0, 0, 0, 0) };
                Grid.SetColumnSpan(line, 3); Add(line, r, 0);
                var a = new TextBlock { Text = action, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 8, 0, 8) };
                Add(a, r, 0);
                kb.Margin = new Thickness(0, 6, 0, 6); pad.Margin = new Thickness(0, 6, 0, 6);
                Add(kb, r, 1); Add(pad, r, 2);
                r++;
            }
            return new Border
            {
                Child = g, CornerRadius = new CornerRadius(8), Padding = new Thickness(16, 12, 16, 8), BorderThickness = new Thickness(1),
                Background = Res("CardBackgroundFillColorDefaultBrush"), BorderBrush = Res("CardStrokeColorDefaultBrush"),
            };
        }

        private static TextBlock Section(string text) => new TextBlock
        {
            Text = text, Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"], Margin = new Thickness(2, 6, 0, 0),
        };

        private UIElement ControlsView()
        {
            var root = new StackPanel { Spacing = 8, MinWidth = 600 };
            root.Children.Add(Section("Buttons"));
            root.Children.Add(ControlsTable("NES button", new[]
            {
                ("D-pad", Keys(false, "↑", "↓", "←", "→"), Keys(true, "~D-pad or left stick")),
                ("A", Keys(false, "Z"), Keys(true, "A")),
                ("B", Keys(false, "X"), Keys(true, "B")),
                ("Start", Keys(false, "Enter"), Keys(true, "Start")),
                ("Select", Keys(false, "Right Shift"), Keys(true, "Back")),
            }));
            root.Children.Add(Section("Shortcuts"));
            root.Children.Add(ControlsTable(null, new[]
            {
                ("Reset game", Keys(false, "Enter", "+", "Right Shift"), Keys(true, "Start", "+", "Back")),
                ("Back to the menu", Keys(false, "Right Shift", "+", "X"), Keys(true, "Back", "+", "B")),
                ("Fullscreen", Keys(false, "F11", "or", "Alt", "+", "Enter"), Keys(true, "-")),
                ("Leave fullscreen / quit", Keys(false, "Esc"), Keys(true, "-")),
            }));
            root.Children.Add(Section("In the game menu"));
            root.Children.Add(new TextBlock
            {
                Text = "Arrows or D-pad move the highlight; Left / Right (LB / RB on a controller) change the page; Z, Enter or A starts the game. You can also click a game with the mouse.",
                TextWrapping = TextWrapping.Wrap, Foreground = Res("TextFillColorSecondaryBrush"), Margin = new Thickness(2, 0, 0, 4),
            });
            return root;
        }

        private async void ShowControls_Click(object sender, RoutedEventArgs e)
        {
            Engine.eng_pause_audio(1);
            var dlg = new ContentDialog
            {
                Title = "Controls", Content = new ScrollViewer { Content = ControlsView(), VerticalScrollBarVisibility = ScrollBarVisibility.Auto },
                CloseButtonText = "Close", DefaultButton = ContentDialogButton.Close, XamlRoot = Content.XamlRoot,
            };
            dlg.Resources["ContentDialogMaxWidth"] = 760.0;
            try { await dlg.ShowAsync(); } catch (Exception) { }
            Engine.eng_pause_audio(0);
            AfterMenu();
        }

        // ---------- Help > About ----------
        private string EditionName
        {
            get
            {
#if BYOD
                return "Recompiled (Modern)";   // SGVCD300-Recompiled: no games inside, the player's own disc
#else
                // the single-file build runs from the folder it unpacked itself to, not from the .exe's folder
                bool single = !string.Equals(Path.GetFullPath(_baseDir).TrimEnd('\\'), Path.GetFullPath(_exeDir).TrimEnd('\\'), StringComparison.OrdinalIgnoreCase);
                return single ? "PC (Modern)" : "WinUI";
#endif
            }
        }

        private static string AppVersion
        {
            get
            {
                var v = typeof(MainWindow).Assembly.GetName().Version;
                return v == null ? "" : $"{v.Major}.{v.Minor}.{v.Build}";
            }
        }

        private UIElement AboutView()
        {
            var root = new StackPanel { Spacing = 14, MinWidth = 440, MaxWidth = 520 };
            var head = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 16 };
            string icon = Path.Combine(_baseDir, "icon.ico");
            if (File.Exists(icon)) head.Children.Add(new Image { Source = new BitmapImage(new Uri(icon)), Width = 64, Height = 64, VerticalAlignment = VerticalAlignment.Center });
            var names = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Spacing = 2 };
            names.Children.Add(new TextBlock { Text = "SGVCD300", Style = (Style)Application.Current.Resources["TitleTextBlockStyle"] });
            names.Children.Add(new TextBlock { Text = $"Version {AppVersion}  ·  {EditionName} edition", Foreground = Res("TextFillColorSecondaryBrush") });
            head.Children.Add(names);
            root.Children.Add(head);
            root.Children.Add(new TextBlock { Text = "A player for the Super Game VCD 300 disc's game menu and its NES games.", TextWrapping = TextWrapping.Wrap });

            var card = new StackPanel { Spacing = 6 };
            void Row(string label, UIElement value)
            {
                var g = new Grid { ColumnSpacing = 12 };
                g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(90) });
                g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                g.Children.Add(new TextBlock { Text = label, Foreground = Res("TextFillColorSecondaryBrush"), VerticalAlignment = VerticalAlignment.Center });
                Grid.SetColumn((FrameworkElement)value, 1); g.Children.Add(value);
                card.Children.Add(g);
            }
            Row("Author", new TextBlock { Text = "steb-git" });
            Row("License", new TextBlock { Text = "MIT License  ·  Copyright (c) 2026 steb-git", TextWrapping = TextWrapping.Wrap });
            string url = Engine.RepoUrl;
            var link = new HyperlinkButton { Content = url, Padding = new Thickness(0), HorizontalAlignment = HorizontalAlignment.Left };
            if (Uri.TryCreate(url, UriKind.Absolute, out var uri)) link.NavigateUri = uri;
            Row("Project", link);
            root.Children.Add(new Border
            {
                Child = card, CornerRadius = new CornerRadius(8), Padding = new Thickness(16, 12, 16, 12), BorderThickness = new Thickness(1),
                Background = Res("CardBackgroundFillColorDefaultBrush"), BorderBrush = Res("CardStrokeColorDefaultBrush"),
            });

            string credits = "SDL2 (zlib license), Windows App SDK, Win2D and .NET (MIT license)";
#if BYOD
            credits += ", pl_mpeg by Dominic Szablewski (MIT license)";
#endif
            // libtcc.dll: unmodified, separate and replaceable (LGPL 2.1 section 6); notices ship in licenses\
            credits += ", and TinyCC (GNU LGPL 2.1), which recompiles the games on this PC";
            root.Children.Add(new TextBlock { Text = "Made with " + credits + ".", FontSize = 12, TextWrapping = TextWrapping.Wrap, Foreground = Res("TextFillColorSecondaryBrush") });
            root.Children.Add(new TextBlock
            {
                Text = "Not affiliated with the makers of the disc. The games and the disc's pictures belong to their owners.",
                FontSize = 12, TextWrapping = TextWrapping.Wrap, Foreground = Res("TextFillColorTertiaryBrush"),
            });
            return root;
        }

        private async void About_Click(object sender, RoutedEventArgs e)
        {
            Engine.eng_pause_audio(1);
            var dlg = new ContentDialog { Title = "About", Content = AboutView(), CloseButtonText = "Close", DefaultButton = ContentDialogButton.Close, XamlRoot = Content.XamlRoot };
            try { await dlg.ShowAsync(); } catch (Exception) { }
            Engine.eng_pause_audio(0);
            AfterMenu();
        }

        // ---------- easter egg ----------
        private const int EggClicks = 10;
        private const double RainSeconds = 5.0, SpawnSeconds = 4.0, FadeSeconds = 0.4;
        private int _iconClicks;
        private DateTime _lastIconClick;
        private Canvas? _rain;
        private readonly Stopwatch _rainClock = new();
        private double _rainLast, _spawnDebt;
        private readonly Random _rng = new();
        private BitmapImage? _crine;
        private sealed class Flake { public Image Img = null!; public double X, Y, Vy, Size, SwayAmp, SwayFreq, Phase, Angle, Spin; public RotateTransform Rot = null!; }
        private readonly List<Flake> _flakes = new();

        private string CrinePath => Path.Combine(_baseDir, "crine.png");

        private void AppIcon_PointerPressed(object sender, PointerRoutedEventArgs e)
        {
            if (!e.GetCurrentPoint(AppIcon).Properties.IsLeftButtonPressed) return;
            e.Handled = true;
            IconPressed();
        }

        /// counts presses; ten in a row (less than 1.5 s apart) start the rain
        private bool IconPressed()
        {
            var now = DateTime.Now;
            if ((now - _lastIconClick).TotalSeconds > 1.5) _iconClicks = 0;
            _lastIconClick = now;
            if (_rain != null) return false;
            if (++_iconClicks < EggClicks) return false;
            _iconClicks = 0;
            return StartRain();
        }

        private bool StartRain()
        {
            if (_rain != null || !File.Exists(CrinePath)) return false;
            _crine ??= new BitmapImage(new Uri(CrinePath)) { DecodePixelWidth = 128 };
            _rain = new Canvas { IsHitTestVisible = false, Margin = ScreenFrame.Margin };
            Grid.SetRow(_rain, 1);
            _rain.SizeChanged += (s, e) => { if (_rain != null) _rain.Clip = new RectangleGeometry { Rect = new Windows.Foundation.Rect(0, 0, e.NewSize.Width, e.NewSize.Height) }; };
            Root.Children.Add(_rain);
            _flakes.Clear();
            _rainLast = 0; _spawnDebt = 0;
            _rainClock.Restart();
            CompositionTarget.Rendering += RainTick;
            return true;
        }

        private void RainTick(object? sender, object e) => RainStep(_rainClock.Elapsed.TotalSeconds);

        /// one animation step at time t (seconds since the rain began)
        private void RainStep(double t)
        {
            if (_rain == null) return;
            double dt = Math.Clamp(t - _rainLast, 0, 0.1);
            _rainLast = t;
            double w = _rain.ActualWidth > 0 ? _rain.ActualWidth : ScreenFrame.ActualWidth > 0 ? ScreenFrame.ActualWidth : 704;
            double h = _rain.ActualHeight > 0 ? _rain.ActualHeight : ScreenFrame.ActualHeight > 0 ? ScreenFrame.ActualHeight : 576;
            if (t < SpawnSeconds)
            {
                _spawnDebt += dt * 16;   // about 16 a second
                while (_spawnDebt >= 1) { _spawnDebt -= 1; Spawn(w, h); }
            }
            for (int i = _flakes.Count - 1; i >= 0; i--)
            {
                var f = _flakes[i];
                f.Y += f.Vy * dt;
                f.Angle += f.Spin * dt;
                double x = f.X + Math.Sin(t * f.SwayFreq + f.Phase) * f.SwayAmp;
                Canvas.SetLeft(f.Img, x - f.Size / 2);
                Canvas.SetTop(f.Img, f.Y - f.Size / 2);
                f.Rot.Angle = f.Angle;
                if (f.Y - f.Size > h) { _rain.Children.Remove(f.Img); _flakes.RemoveAt(i); }
            }
            if (t >= RainSeconds) _rain.Opacity = Math.Max(0, 1 - (t - RainSeconds) / FadeSeconds);
            if (t >= RainSeconds + FadeSeconds) EndRain(showPopup: true);
        }

        private void Spawn(double w, double h)
        {
            double size = 26 + _rng.NextDouble() * 34;
            var rot = new RotateTransform { CenterX = size / 2, CenterY = size / 2 };
            var f = new Flake
            {
                Size = size, X = _rng.NextDouble() * w, Y = -size,
                Vy = h / (2.2 + _rng.NextDouble() * 1.8) * (0.8 + size / 120),   // bigger ones (nearer) fall a little faster
                SwayAmp = 8 + _rng.NextDouble() * 22, SwayFreq = 1.2 + _rng.NextDouble() * 1.6, Phase = _rng.NextDouble() * Math.PI * 2,
                Angle = _rng.NextDouble() * 40 - 20, Spin = _rng.NextDouble() * 60 - 30, Rot = rot,
            };
            f.Img = new Image { Source = _crine, Width = size, Height = size, RenderTransform = rot, Opacity = 0.75 + _rng.NextDouble() * 0.25 };
            _rain!.Children.Add(f.Img);
            _flakes.Add(f);
        }

        private void EndRain(bool showPopup)
        {
            CompositionTarget.Rendering -= RainTick;
            _rainClock.Stop();
            if (_rain != null) Root.Children.Remove(_rain);
            _rain = null;
            _flakes.Clear();
            if (showPopup && _selfTestDir == null) _ = ShowCrine();
        }

        private UIElement CrineView()
        {
            var col = new StackPanel { Spacing = 12, HorizontalAlignment = HorizontalAlignment.Center, Padding = new Thickness(24, 8, 24, 0) };
            if (File.Exists(CrinePath))
                col.Children.Add(new Image { Source = new BitmapImage(new Uri(CrinePath)), Width = 160, Height = 160, HorizontalAlignment = HorizontalAlignment.Center });
            col.Children.Add(new TextBlock { Text = "IM CRINE BRU", FontSize = 32, FontWeight = FontWeights.Bold, HorizontalAlignment = HorizontalAlignment.Center });
            return col;
        }

        private async System.Threading.Tasks.Task ShowCrine()
        {
            if (Content.XamlRoot == null) return;
            Engine.eng_pause_audio(1);
            var dlg = new ContentDialog { Content = CrineView(), CloseButtonText = "Close", DefaultButton = ContentDialogButton.Close, XamlRoot = Content.XamlRoot };
            try { await dlg.ShowAsync(); } catch (Exception) { }
            Engine.eng_pause_audio(0);
            AfterMenu();
        }

        /// --selftest: press the icon ten times, run the rain by hand, build the popup and Controls views
        private void ExtrasSelfTest(List<string> log)
        {
            bool started = false;
            for (int i = 0; i < EggClicks; i++) started |= IconPressed();
            log.Add($"easter egg: crine.png present {File.Exists(CrinePath)}, rain started after {EggClicks} presses: {started}");
            CompositionTarget.Rendering -= RainTick;   // stepped by hand below
            int most = 0;
            for (double t = 0; t <= 3.0; t += 1.0 / 60) { RainStep(t); most = Math.Max(most, _flakes.Count); }
            log.Add($"rain: {most} icons falling at most during the first 3 s");
            RainStep(RainSeconds + FadeSeconds + 0.01);
            log.Add($"rain ended at {RainSeconds + FadeSeconds:F1} s: overlay removed {_rain == null}");
            CrineView(); ControlsView(); AboutView();
            log.Add($"popup, Controls and About views built; About: version {AppVersion}, {EditionName} edition, project {Engine.RepoUrl}");
        }
    }
}
