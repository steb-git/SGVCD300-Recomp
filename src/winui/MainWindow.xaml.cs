using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using Microsoft.Graphics.Canvas;
using Microsoft.Graphics.Canvas.Text;
using Microsoft.Graphics.Canvas.UI.Xaml;
using Microsoft.UI.Input;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.Foundation;
using Windows.Graphics;
using Windows.Graphics.DirectX;
using Windows.System;
using Windows.UI.Core;

namespace SGVCD300
{
    public sealed partial class MainWindow : Window
    {
        // files that come with the app (in the single-file build: the folder it unpacked itself to)
        private readonly string _baseDir = AppContext.BaseDirectory;
        // the folder the .exe really sits in: settings.ini is kept there
        private static readonly string _exeDir = Path.GetDirectoryName(Environment.ProcessPath) ?? AppContext.BaseDirectory;
        private readonly List<RadioMenuFlyoutItem> _shaderItems = new();
        private bool _engineOk, _focused = true, _fullscreen, _closing;
        private int _filter, _rumble = 1;
        private byte[] _pixels = Array.Empty<byte>();
        private CanvasBitmap? _bitmap;
        private Rect _dest;
        private int _kind = -1;
        private int _lastSelected = -1;
        private CanvasControl Screen = null!;

        private void CreateScreen()
        {
            Screen = new CanvasControl { ClearColor = Microsoft.UI.Colors.Black, IsTabStop = true };
            Screen.Draw += Screen_Draw;
            Screen.PointerMoved += Screen_PointerMoved;
            Screen.PointerPressed += Screen_PointerPressed;
            ScreenFrame.Child = Screen;
        }

        private readonly string? _selfTestDir;

        /// selfTestDir: --selftest run (window never shown, no sound, no controller, settings not saved)
        public MainWindow(string? selfTestDir = null)
        {
            _selfTestDir = selfTestDir;
            InitializeComponent();
            CreateScreen();
            AppIcon.PointerPressed += AppIcon_PointerPressed;   // easter egg (MainWindow.Extras.cs)

            // title bar: our own content (menu bar) in the title bar area, Mica behind everything
            ExtendsContentIntoTitleBar = true;
            SetTitleBar(DragArea);
            AppWindow.TitleBar.PreferredHeightOption = TitleBarHeightOption.Tall;
            string icon = Path.Combine(_baseDir, "icon.ico");
            if (File.Exists(icon))
            {
                AppWindow.SetIcon(icon);
                AppIcon.Source = new BitmapImage(new Uri(icon));
            }

            if (_selfTestDir == null) LoadSettings();
            int r = Engine.eng_init(_baseDir, _selfTestDir == null ? Engine.FlagAudio | Engine.FlagPad : 0);
            _engineOk = r >= 0;
            if (_engineOk)
            {
                if (_filter >= Engine.eng_filter_count()) _filter = 0;
                for (int i = 0; i < Engine.eng_filter_count(); i++)
                {
                    var item = new RadioMenuFlyoutItem { Text = Engine.FilterName(i), GroupName = "shader", Tag = i, IsChecked = i == _filter };
                    item.Click += Shader_Click;
                    _shaderItems.Add(item);
                    ShaderMenu.Items.Add(item);
                }
                Engine.eng_set_filter(_filter);
                Engine.eng_set_rumble(_rumble);
            }
            RumbleItem.IsChecked = _rumble != 0;
            UpdateGameItems();
            StatusText.Text = !_engineOk ? "The engine could not start (engine.dll or SDL2.dll missing?)"
                            : r == 1 ? "Menu pictures not found (pages folder missing)" : Engine.Status;
            UpdateStatusRight();
#if BYOD
            Title = "SGVCD300 Recompiled";   // taskbar and Alt+Tab name of this edition
            ByodInit();   // the player's own disc: open the imported copy, or ask for a dump
#endif

            // size: the 704x576 picture plus title bar and status line, scaled for this screen
            double scale = GetDpiForWindow(WinRT.Interop.WindowNative.GetWindowHandle(this)) / 96.0;
            AppWindow.Resize(new SizeInt32((int)((704 + 16) * scale), (int)((576 + 48 + 32) * scale)));
            if (_selfTestDir != null) { _ = SelfTest(r); return; }
            if (_fullscreen) { _fullscreen = false; SetFullscreen(true); }

            Activated += (s, e) => _focused = e.WindowActivationState != WindowActivationState.Deactivated;
            Closed += OnClosed;
            Root.Loaded += (s, e) => Screen.Focus(FocusState.Programmatic);
            Screen.KeyDown += Screen_KeyDown;
            CompositionTarget.Rendering += OnRendering;
        }

        [DllImport("user32.dll")] private static extern uint GetDpiForWindow(IntPtr hwnd);

        // ---------- loop ----------
        private void OnRendering(object? sender, object e)
        {
            if (!_engineOk || _closing) return;
#if BYOD
            if (_noDisc) return;   // the "Add your disc" screen is up
#endif
            int ev = Engine.eng_tick(ReadKeyboard(), _focused ? 1 : 0);
            if ((ev & (Engine.EvStarted | Engine.EvClosed)) != 0) UpdateGameItems();
            if ((ev & Engine.EvStatus) != 0) StatusText.Text = Engine.Status;
            if (Engine.eng_in_game() == 0)   // in the game menu the status line names the highlighted game
            {
                int sel = Engine.eng_selected_game();
                if (sel != _lastSelected) { _lastSelected = sel; StatusText.Text = "Highlighted: " + Engine.GameLabel(sel); }
            }
            else _lastSelected = -1;
            Screen.Invalidate();
        }

        private static bool Down(VirtualKey k) =>
            (InputKeyboardSource.GetKeyStateForCurrentThread(k) & CoreVirtualKeyStates.Down) != 0;

        /// Keyboard to NES buttons (arrows, Z = A, X = B, Enter = Start, Right Shift = Select). Nothing while a
        /// menu or dialog is open, or while Alt is held (Alt+Enter is fullscreen, not Start).
        private int ReadKeyboard()
        {
            if (!_focused || Content.XamlRoot == null || VisualTreeHelper.GetOpenPopupsForXamlRoot(Content.XamlRoot).Count > 0) return 0;
            if (Down(VirtualKey.Menu)) return 0;
            int b = 0;
            if (Down(VirtualKey.Z)) b |= Engine.A;
            if (Down(VirtualKey.X)) b |= Engine.B;
            if (Down(VirtualKey.Enter)) b |= Engine.Start;
            if (Down(VirtualKey.RightShift)) b |= Engine.Select;
            if (Down(VirtualKey.Up)) b |= Engine.Up;
            if (Down(VirtualKey.Down)) b |= Engine.Down;
            if (Down(VirtualKey.Left)) b |= Engine.Left;
            if (Down(VirtualKey.Right)) b |= Engine.Right;
            return b;
        }

        // the game keys must not move keyboard focus around the window
        private void Screen_KeyDown(object sender, KeyRoutedEventArgs e)
        {
            switch (e.Key)
            {
                case VirtualKey.Up: case VirtualKey.Down: case VirtualKey.Left: case VirtualKey.Right:
                case VirtualKey.Enter: case VirtualKey.Space: case VirtualKey.Z: case VirtualKey.X:
                    e.Handled = true; break;
            }
        }

        // ---------- drawing ----------
        private void Screen_Draw(CanvasControl sender, CanvasDrawEventArgs args)
        {
            if (_engineOk) DrawScreen(sender, args.DrawingSession, sender.Size.Width, sender.Size.Height);
        }

        private void DrawScreen(ICanvasResourceCreator sender, CanvasDrawingSession ds, double cw, double ch)
        {
            {   // the CRT shaders draw at the picture's real size on screen (game pictures are 4:3)
                double gw = cw, gh = cw * 3 / 4;
                if (gh > ch) { gh = ch; gw = ch * 4 / 3; }
                float dpi = sender is CanvasControl cc ? cc.Dpi : 96;
                Engine.eng_set_target((int)(gw * dpi / 96 + 0.5), (int)(gh * dpi / 96 + 0.5));
            }
            IntPtr p = Engine.eng_screen(out int w, out int h, out int kind);
            _kind = kind;
            if (kind == Engine.KindFailed || p == IntPtr.Zero || w <= 0 || h <= 0)
            {
                var fmt = new CanvasTextFormat { FontSize = 16, HorizontalAlignment = CanvasHorizontalAlignment.Center,
                                                 VerticalAlignment = CanvasVerticalAlignment.Center, WordWrapping = CanvasWordWrapping.Wrap };
                ds.DrawText(Engine.Status + "\n\nSelect + B (Right Shift + X) or Game > Home to go back.",
                            new Rect(24, 0, Math.Max(1, cw - 48), ch), Microsoft.UI.Colors.White, fmt);
                return;
            }
            int bytes = w * h * 4;
            if (_pixels.Length != bytes) _pixels = new byte[bytes];
            Marshal.Copy(p, _pixels, 0, bytes);
            if (_bitmap == null || _bitmap.SizeInPixels.Width != w || _bitmap.SizeInPixels.Height != h)
            {
                _bitmap?.Dispose();
                _bitmap = CanvasBitmap.CreateFromBytes(sender, _pixels, w, h, DirectXPixelFormat.B8G8R8A8UIntNormalized, 96);
            }
            else _bitmap.SetPixelBytes(_pixels);

            // fit in the control, keeping the shape: menu pages 704:576, games 4:3
            double aspect = kind == Engine.KindMenu ? (double)Engine.MenuWidth / Engine.MenuHeight : 4.0 / 3.0;
            double dw = cw, dh = cw / aspect;
            if (dh > ch) { dh = ch; dw = ch * aspect; }
            _dest = new Rect((cw - dw) / 2, (ch - dh) / 2, dw, dh);
            var interp = kind == Engine.KindGame && Engine.eng_filter_linear(_filter) == 0
                ? CanvasImageInterpolation.NearestNeighbor : CanvasImageInterpolation.Linear;
            ds.DrawImage(_bitmap, _dest, new Rect(0, 0, w, h), 1.0f, interp);
        }

        // ---------- mouse on the menu ----------
        private bool MenuPoint(PointerRoutedEventArgs e, out int x, out int y)
        {
            var pt = e.GetCurrentPoint(Screen).Position;
            x = y = 0;
            if (_kind != Engine.KindMenu || _dest.Width <= 0) return false;
            x = (int)((pt.X - _dest.X) * Engine.MenuWidth / _dest.Width);
            y = (int)((pt.Y - _dest.Y) * Engine.MenuHeight / _dest.Height);
            return true;
        }
        private void Screen_PointerMoved(object sender, PointerRoutedEventArgs e)
        {
            if (MenuPoint(e, out int x, out int y)) Engine.eng_pointer(x, y, 0);
        }
        private void Screen_PointerPressed(object sender, PointerRoutedEventArgs e)
        {
            Screen.Focus(FocusState.Pointer);
            if (e.GetCurrentPoint(Screen).Properties.IsLeftButtonPressed && MenuPoint(e, out int x, out int y))
                Engine.eng_pointer(x, y, 1);
        }

        // ---------- menu commands ----------
        private void Home_Click(object sender, RoutedEventArgs e) { Engine.eng_home(); AfterMenu(); }
        private void Reset_Click(object sender, RoutedEventArgs e) { Engine.eng_reset(); AfterMenu(); }
        private void Exit_Click(object sender, RoutedEventArgs e) => Close();
        private void Fullscreen_Click(object sender, RoutedEventArgs e) { SetFullscreen(!_fullscreen); AfterMenu(); }

        private void Shader_Click(object sender, RoutedEventArgs e)
        {
            if (sender is RadioMenuFlyoutItem item && item.Tag is int f)
            {
                _filter = f;
                Engine.eng_set_filter(f);
                SaveSettings();
                UpdateStatusRight();
            }
            AfterMenu();
        }

        private void Rumble_Click(object sender, RoutedEventArgs e)
        {
            _rumble = RumbleItem.IsChecked ? 1 : 0;
            Engine.eng_set_rumble(_rumble);
            SaveSettings();
            UpdateStatusRight();
            AfterMenu();
        }

        // ---------- Controls > Check for controllers ----------
        private async void Pads_Click(object sender, RoutedEventArgs e)
        {
            Engine.eng_pause_audio(1);
            var dlg = new ContentDialog
            {
                Title = "Controllers", XamlRoot = Content.XamlRoot,
                PrimaryButtonText = "Test rumble", SecondaryButtonText = "Scan again", CloseButtonText = "Close",
                DefaultButton = ContentDialogButton.Close,
            };
            void Fill()
            {
                var pads = Engine.Pads();
                dlg.Content = PadsView(pads);
                var active = pads.Find(p => p.InUse);
                dlg.IsPrimaryButtonEnabled = active != null && active.Rumble == 1 && _rumble != 0;
            }
            Fill();
            dlg.PrimaryButtonClick += (s, a) => { a.Cancel = true; Engine.eng_pad_test_rumble(); };
            dlg.SecondaryButtonClick += (s, a) => { a.Cancel = true; Fill(); };
            try { await dlg.ShowAsync(); } catch (Exception) { }
            Engine.eng_pause_audio(0);
            AfterMenu();
        }

        private static Brush Res(string key) => (Brush)Application.Current.Resources[key];

        private static string KindName(int kind) => kind switch
        {
            -1 => "Joystick (not a gamepad layout)",
            1 => "Xbox 360 controller",
            2 => "Xbox One / Series controller",
            3 => "PlayStation 3 controller",
            4 => "PlayStation 4 controller",
            5 => "Nintendo Switch Pro controller",
            6 => "Virtual controller",
            7 => "PlayStation 5 controller",
            8 => "Amazon Luna controller",
            9 => "Google Stadia controller",
            10 => "NVIDIA Shield controller",
            11 or 12 or 13 => "Nintendo Joy-Con",
            _ => "Gamepad",
        };

        /// a small rounded label with an optional icon
        private static Border Pill(string text, string? glyph, bool accent = false)
        {
            var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
            var fg = accent ? Res("TextOnAccentFillColorPrimaryBrush") : Res("TextFillColorPrimaryBrush");
            if (glyph != null) row.Children.Add(new FontIcon { Glyph = glyph, FontSize = 12, Foreground = fg });
            row.Children.Add(new TextBlock { Text = text, FontSize = 12, Foreground = fg, VerticalAlignment = VerticalAlignment.Center });
            return new Border
            {
                Child = row, CornerRadius = new CornerRadius(10), Padding = new Thickness(8, 3, 10, 3),
                Background = accent ? Res("AccentFillColorDefaultBrush") : Res("SubtleFillColorSecondaryBrush"),
            };
        }

        private UIElement PadsView(List<Engine.PadInfo> pads)
        {
            var root = new StackPanel { Spacing = 10, MinWidth = 420 };
            if (pads.Count == 0)
            {
                var empty = new StackPanel { Spacing = 8, Padding = new Thickness(0, 16, 0, 16), HorizontalAlignment = HorizontalAlignment.Center };
                empty.Children.Add(new FontIcon { Glyph = "\uE7FC", FontSize = 48, Foreground = Res("TextFillColorSecondaryBrush") });
                empty.Children.Add(new TextBlock { Text = "No controller connected", FontSize = 16, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold, HorizontalAlignment = HorizontalAlignment.Center });
                empty.Children.Add(new TextBlock
                {
                    Text = "Connect one by USB or Bluetooth, then choose Scan again.\nThe keyboard always works.",
                    TextAlignment = TextAlignment.Center, Foreground = Res("TextFillColorSecondaryBrush"), HorizontalAlignment = HorizontalAlignment.Center,
                });
                root.Children.Add(empty);
            }
            else
            {
                root.Children.Add(new TextBlock
                {
                    Text = pads.Count == 1 ? "1 controller connected" : $"{pads.Count} controllers connected",
                    Foreground = Res("TextFillColorSecondaryBrush"),
                });
                foreach (var p in pads)
                {
                    var grid = new Grid { ColumnSpacing = 14 };
                    grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                    grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                    var icon = new FontIcon
                    {
                        Glyph = "\uE7FC", FontSize = 30, VerticalAlignment = VerticalAlignment.Center,
                        Foreground = p.InUse ? Res("AccentTextFillColorPrimaryBrush") : Res("TextFillColorSecondaryBrush"),
                    };
                    grid.Children.Add(icon);
                    var text = new StackPanel { Spacing = 2 };
                    Grid.SetColumn(text, 1);
                    text.Children.Add(new TextBlock { Text = p.Name, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis });
                    text.Children.Add(new TextBlock { Text = KindName(p.Kind), FontSize = 12, Foreground = Res("TextFillColorSecondaryBrush") });
                    var pills = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, Margin = new Thickness(0, 6, 0, 0) };
                    if (p.InUse) pills.Children.Add(Pill("In use", "\uE73E", accent: true));
                    else pills.Children.Add(Pill("Not in use", null));
                    if (p.Rumble == 1) pills.Children.Add(Pill(_rumble != 0 ? "Rumble" : "Rumble (off)", "\uE877"));
                    else if (p.Rumble == 0) pills.Children.Add(Pill("No rumble", null));
                    switch (p.Battery)
                    {
                        case 0: pills.Children.Add(Pill("Battery empty", "\uE850")); break;
                        case 1: pills.Children.Add(Pill("Battery low", "\uE851")); break;
                        case 2: pills.Children.Add(Pill("Battery medium", "\uE855")); break;
                        case 3: pills.Children.Add(Pill("Battery full", "\uE83F")); break;
                        case 4: pills.Children.Add(Pill("Wired", null)); break;
                    }
                    text.Children.Add(pills);
                    grid.Children.Add(text);
                    root.Children.Add(new Border
                    {
                        Child = grid, CornerRadius = new CornerRadius(8), Padding = new Thickness(14, 12, 14, 12),
                        BorderThickness = new Thickness(1),
                        Background = Res("CardBackgroundFillColorDefaultBrush"), BorderBrush = Res("CardStrokeColorDefaultBrush"),
                    });
                }
            }
            root.Children.Add(new TextBlock
            {
                Text = $"Rumble is {(_rumble != 0 ? "on" : "off")} (Controls > Rumble). The games read the controller marked \u201cIn use\u201d; the keyboard always works too.",
                FontSize = 12, TextWrapping = TextWrapping.Wrap, Foreground = Res("TextFillColorSecondaryBrush"),
            });
            return root;
        }

        private async System.Threading.Tasks.Task ShowDialog(string title, string text, bool mono)
        {
            Engine.eng_pause_audio(1);
            var body = new TextBlock { Text = text, TextWrapping = TextWrapping.Wrap, IsTextSelectionEnabled = true };
            if (mono) body.FontFamily = new FontFamily("Cascadia Mono, Consolas");
            var dlg = new ContentDialog { Title = title, Content = body, CloseButtonText = "OK", XamlRoot = Content.XamlRoot,
                                          DefaultButton = ContentDialogButton.Close };
            try { await dlg.ShowAsync(); } catch (Exception) { }
            Engine.eng_pause_audio(0);
            AfterMenu();
        }

        private void Fullscreen_Accelerator(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
        {
            SetFullscreen(!_fullscreen);
            args.Handled = true;
        }

        private void Escape_Accelerator(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
        {
            if (_fullscreen) SetFullscreen(false); else Close();
            args.Handled = true;
        }

        private void AfterMenu() => Screen.Focus(FocusState.Programmatic);

        // ---------- window state ----------
        private void SetFullscreen(bool on)
        {
            if (on == _fullscreen) return;
            _fullscreen = on;
            AppWindow.SetPresenter(on ? AppWindowPresenterKind.FullScreen : AppWindowPresenterKind.Overlapped);
            TitleBarArea.Visibility = on ? Visibility.Collapsed : Visibility.Visible;
            StatusBar.Visibility = on ? Visibility.Collapsed : Visibility.Visible;
            ScreenFrame.Margin = on ? new Thickness(0) : new Thickness(8, 0, 8, 0);
            ScreenFrame.CornerRadius = on ? new CornerRadius(0) : new CornerRadius(8);
            FullscreenItem.IsChecked = on;
            SaveSettings();
        }

        private void UpdateGameItems()
        {
            bool inGame = _engineOk && Engine.eng_in_game() != 0;
            HomeItem.IsEnabled = inGame;
            ResetItem.IsEnabled = inGame;
#if BYOD
            const string app = "SGVCD300 Recompiled";
#else
            const string app = "SGVCD300";
#endif
            TitleText.Text = inGame ? $"{app}  ·  {Engine.GameLabel(Engine.eng_game_no())}" : $"{app}  ·  Game menu";
        }

        private void UpdateStatusRight()
        {
            StatusRight.Text = _engineOk ? $"{Engine.FilterName(_filter)}   ·   Rumble {(_rumble != 0 ? "on" : "off")}" : "";
        }

        private void OnClosed(object sender, WindowEventArgs args)
        {
            _closing = true;
            CompositionTarget.Rendering -= OnRendering;
            SaveSettings();
            if (_engineOk) Engine.eng_shutdown();
            _bitmap?.Dispose();
        }

        // ---------- settings.ini (next to the program) ----------
        private string SettingsPath => Path.Combine(_exeDir, "settings.ini");

        private void LoadSettings()
        {
            try
            {
                if (!File.Exists(SettingsPath)) return;
                foreach (var line in File.ReadAllLines(SettingsPath))
                {
                    var kv = line.Split('=', 2);
                    if (kv.Length != 2 || !int.TryParse(kv[1].Trim(), out int v)) continue;
                    switch (kv[0].Trim())
                    {
                        case "shader": _filter = Math.Max(0, v); break;
                        case "rumble": _rumble = v != 0 ? 1 : 0; break;
                        case "fullscreen": _fullscreen = v != 0; break;
                    }
                }
            }
            catch (Exception) { }
        }

        // ---------- --selftest <dir>: draw the menu and a game off-screen to PNG files, log what happened ----------
        [DllImport("engine.dll", CallingConvention = CallingConvention.Cdecl)] private static extern int eng_start_game(int n);
        [DllImport("engine.dll", CallingConvention = CallingConvention.Cdecl)] private static extern void eng_test_frame(int buttons);

        private async System.Threading.Tasks.Task Render(string name, double w, double h)
        {
            var device = CanvasDevice.GetSharedDevice();
            using var target = new CanvasRenderTarget(device, (float)w, (float)h, 96);
            using (var ds = target.CreateDrawingSession()) { ds.Clear(Microsoft.UI.Colors.Black); DrawScreen(device, ds, w, h); }
            _bitmap?.Dispose(); _bitmap = null;   /* made on the test device; the window makes its own */
            await target.SaveAsync(Path.Combine(_selfTestDir!, name));
        }

        private async System.Threading.Tasks.Task SelfTest(int initResult)
        {
            var log = new List<string> { $"engine init {initResult}, ok {_engineOk}", $"status: {Engine.Status}" };
            try
            {
                Directory.CreateDirectory(_selfTestDir!);
#if BYOD
                await ByodSelfTest(log);
                if (_noDisc) throw new InvalidOperationException("no disc open: the game checks were skipped");
#endif
                log.Add($"menus: {Menu.Items.Count} headings, {_shaderItems.Count} shaders, title \"{TitleText.Text}\"");
                Engine.eng_tick(Engine.Down, 1);   // press Down: highlight moves to row 2
                Engine.eng_tick(0, 1);
                await Render("menu.png", 704, 576);
                log.Add($"menu drawn, kind {_kind}, dest {_dest}");
                log.Add($"start game 1: {eng_start_game(1)}, status: {Engine.Status}");
                log.Add($"recompiler: {Engine.RecompNote}");
                UpdateGameItems();
                log.Add($"title \"{TitleText.Text}\", Home enabled {HomeItem.IsEnabled}");
                for (int i = 0; i < 600; i++)
                    eng_test_frame((i >= 90 && i < 96) || (i >= 150 && i < 156) ? Engine.Start : (i >= 200 ? Engine.A | ((i / 60) % 2 == 0 ? Engine.Right : Engine.Left) : 0));
                ExtrasSelfTest(log);
                var pads = Engine.Pads();
                PadsView(pads);
                log.Add($"controllers view built: {pads.Count} device(s) listed (none opened in the self-test)");
                foreach (int f in new[] { 0, 3, 5, 6, 7 })
                {
                    _filter = f; Engine.eng_set_filter(f);
                    await Render($"game_filter{f}.png", 960, 600);   // wider than 4:3: bars at the sides
                    log.Add($"game drawn with {Engine.FilterName(f)}, kind {_kind}, dest {_dest}");
                }
                Engine.eng_tick(Engine.Select | Engine.B, 1);   // Select + B: back to the menu
                log.Add($"after Select + B: in game {Engine.eng_in_game()}, status: {Engine.Status}");
            }
            catch (Exception ex) { log.Add("ERROR " + ex); }
            File.WriteAllLines(Path.Combine(_selfTestDir!, "selftest.txt"), log);
            if (_engineOk) Engine.eng_shutdown();
            _engineOk = false;
            Application.Current.Exit();
        }

        private void SaveSettings()
        {
            if (_selfTestDir != null) return;
            try { File.WriteAllText(SettingsPath, $"shader={_filter}\nrumble={_rumble}\nfullscreen={(_fullscreen ? 1 : 0)}\n"); }
            catch (Exception) { }
        }
    }
}
