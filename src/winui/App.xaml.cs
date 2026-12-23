using System;
using System.IO;
using Microsoft.UI.Xaml;

namespace SGVCD300
{
    public partial class App : Application
    {
        private Window? _window;

        public App()
        {
            InitializeComponent();
            // write any unexpected error next to the program (crash.txt), so a failure can be read afterwards
            UnhandledException += (s, e) =>
            {
                try { File.AppendAllText(Path.Combine(Path.GetDirectoryName(Environment.ProcessPath) ?? AppContext.BaseDirectory, "crash.txt"), DateTime.Now + "\n" + e.Exception + "\n\n"); }
                catch { }
            };
        }

        protected override void OnLaunched(LaunchActivatedEventArgs args)
        {
            // --selftest <folder>: headless check, the window is made but never shown
            string[] cmd = Environment.GetCommandLineArgs();
            int i = Array.IndexOf(cmd, "--selftest");
            if (i >= 0 && i + 1 < cmd.Length)
            {
                try { _window = new MainWindow(cmd[i + 1]); }
                catch (Exception ex)
                {
                    Directory.CreateDirectory(cmd[i + 1]);
                    string log = Path.Combine(cmd[i + 1], "selftest.txt");
                    File.WriteAllText(log, "ERROR in window setup: " + ex + "\n\nXamlReader check of the parts:");
                    ParseCheck(log);
                    Exit();
                }
                return;
            }
            _window = new MainWindow();
            _window.Activate();
        }

        /// Loads parts of MainWindow.xaml with XamlReader (no event handlers), logging before each part, so the
        /// part that fails is known even if loading it ends the process. Diagnostic for --selftest only.
        private static void ParseCheck(string log)
        {
            string path = Path.Combine(AppContext.BaseDirectory, "..", "SGVCD300.WinUI", "MainWindow.xaml");
            if (!File.Exists(path)) { File.AppendAllText(log, "\n(source MainWindow.xaml not found)"); return; }
            string x = File.ReadAllText(path);
            x = System.Text.RegularExpressions.Regex.Replace(x, "\\s(Click|Invoked|Draw|PointerMoved|PointerPressed)=\"[^\"]*\"", "");
            const string ns = " xmlns=\"http://schemas.microsoft.com/winfx/2006/xaml/presentation\" xmlns:x=\"http://schemas.microsoft.com/winfx/2006/xaml\"";
            string Part(string open, string close)
            {
                int a = x.IndexOf(open);
                if (a < 0) return "<Grid" + ns + "/>";
                int b = x.IndexOf(close, a) + close.Length;
                string s = x.Substring(a, b - a);
                int sp = s.IndexOfAny(new[] { ' ', '>' });
                return s.Substring(0, sp) + ns + s.Substring(sp);
            }
            int k0 = x.IndexOf("<KeyboardAccelerator "), k1 = x.IndexOf("</Grid.KeyboardAccelerators>");
            const string m = "<MenuBar" + ns + ">";
            var parts = new (string name, string xaml)[] {
                ("empty MenuBar", "<MenuBar" + ns + "/>"),
                ("MenuBarItem", m + "<MenuBarItem Title=\"Game\"/></MenuBar>"),
                ("MenuFlyoutItem", m + "<MenuBarItem Title=\"Game\"><MenuFlyoutItem Text=\"Home\"/></MenuBarItem></MenuBar>"),
                ("accelerator text", m + "<MenuBarItem Title=\"Game\"><MenuFlyoutItem Text=\"Home\" KeyboardAcceleratorTextOverride=\"Select + B\"/></MenuBarItem></MenuBar>"),
                ("FontIcon", m + "<MenuBarItem Title=\"Game\"><MenuFlyoutItem Text=\"Home\"><MenuFlyoutItem.Icon><FontIcon Glyph=\"&#xE80F;\"/></MenuFlyoutItem.Icon></MenuFlyoutItem></MenuBarItem></MenuBar>"),
                ("separator", m + "<MenuBarItem Title=\"Game\"><MenuFlyoutSeparator/></MenuBarItem></MenuBar>"),
                ("toggle", m + "<MenuBarItem Title=\"View\"><ToggleMenuFlyoutItem Text=\"Fullscreen\"/></MenuBarItem></MenuBar>"),
                ("subitem", m + "<MenuBarItem Title=\"View\"><MenuFlyoutSubItem Text=\"Shader\"/></MenuBarItem></MenuBar>"),
                ("accelerators", "<Grid" + ns + "><Grid.KeyboardAccelerators>" + x.Substring(k0, k1 - k0) + "</Grid.KeyboardAccelerators></Grid>"),
                ("menubar", Part("<MenuBar", "</MenuBar>")),
                ("drag area", Part("<Grid x:Name=\"DragArea\"", "</Grid>")),
                ("status bar", Part("<Grid x:Name=\"StatusBar\"", "</Grid>")),
                ("screen frame", Part("<Border x:Name=\"ScreenFrame\"", "/>")),
            };
            foreach (var (name, xaml) in parts)
            {
                File.AppendAllText(log, "\nloading " + name + " ... ");
                try { Microsoft.UI.Xaml.Markup.XamlReader.Load(xaml); File.AppendAllText(log, "ok"); }
                catch (Exception e) { File.AppendAllText(log, "FAILED: " + e.Message); }
            }
        }
    }
}
