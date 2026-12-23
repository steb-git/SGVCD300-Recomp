using System;
using System.Runtime.InteropServices;

namespace SGVCD300
{
    /// <summary>engine.dll (winui\engine\engine.c): menu, NES core, shaders, sound, controllers.</summary>
    internal static class Engine
    {
        private const string Dll = "engine.dll";

        public const int FlagAudio = 1, FlagPad = 2;
        public const int EvStarted = 1, EvClosed = 2, EvReset = 4, EvStatus = 8;
        public const int KindMenu = 0, KindGame = 1, KindFailed = 2;
        public const int MenuWidth = 704, MenuHeight = 576;

        // NES button bits (nes.h)
        public const int A = 1, B = 2, Select = 4, Start = 8, Up = 16, Down = 32, Left = 64, Right = 128;

        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
        public static extern int eng_init([MarshalAs(UnmanagedType.LPStr)] string baseDir, int flags);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern void eng_shutdown();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern int eng_tick(int kb, int focused);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern IntPtr eng_screen(out int w, out int h, out int kind);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern void eng_pointer(int x, int y, int click);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern void eng_home();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern void eng_reset();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern void eng_set_filter(int f);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern void eng_set_rumble(int on);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern int eng_filter_count();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] private static extern IntPtr eng_filter_name(int f);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern int eng_filter_linear(int f);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] private static extern IntPtr eng_status();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern int eng_in_game();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern int eng_game_no();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern void eng_pause_audio(int pause);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] private static extern int eng_pads_report(byte[] buf, int size);

        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] private static extern IntPtr eng_game_name(int n);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern int eng_selected_game();
        public static string GameName(int n) => Marshal.PtrToStringAnsi(eng_game_name(n)) ?? "";
        /// "13. Fire Dragon (G013.BIN)"
        public static string GameLabel(int n) => $"{n}. {GameName(n)} (G{n:D3}.BIN)";

        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern int eng_pad_rescan();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern int eng_pad_test_rumble();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
        private static extern int eng_pad_info(int i, byte[] name, int size, out int kind, out int inUse, out int rumble, out int battery);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern void eng_set_target(int w, int h);

#if BYOD
        // ---------- bring-your-own-disc edition: importing the player's dump (byod\engine\disc_import.c) ----------
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode)]
        public static extern int eng_import(string source, string library);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern void eng_import_progress(out int done, out int total);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] private static extern void eng_import_counts([Out] int[] counts);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] private static extern IntPtr eng_import_error();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] private static extern IntPtr eng_import_differ();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode)]
        public static extern int eng_open_library(string path);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern void eng_close_library();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] private static extern IntPtr eng_library_info();
        /// unique games recompiled for this PC at the last import, and how many could not be
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] public static extern int eng_import_recompiled(out int failed);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] private static extern IntPtr eng_recomp_error();
        public static string RecompError => Marshal.PtrToStringUTF8(eng_recomp_error()) ?? "";
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] private static extern int eng_import_log(byte[]? buf, int size);
        /// the log of the running or last import ("[  1.23 s] text"; detail lines indented two more spaces)
        public static string ImportLog
        {
            get
            {
                for (int tries = 0; tries < 4; tries++)   // it may grow between the two calls while an import runs
                {
                    int n = eng_import_log(null, 0);
                    if (n <= 1) return "";
                    var b = new byte[n + 16384];
                    int m = eng_import_log(b, b.Length);
                    if (m <= b.Length) return System.Text.Encoding.UTF8.GetString(b, 0, m - 1);
                }
                return "";
            }
        }

        public record ImportResult(int GamesFound, int GamesMatch, int GamesPlayable, int PagesFound, int PagesMatch,
                                   int PagesDecoded, bool HaveReference, bool IsIso, string Error, string Differ);
        public static ImportResult LastImport()
        {
            var c = new int[8];
            eng_import_counts(c);
            return new ImportResult(c[0], c[1], c[2], c[3], c[4], c[5], c[6] != 0, c[7] != 0,
                                    Marshal.PtrToStringUTF8(eng_import_error()) ?? "", Marshal.PtrToStringUTF8(eng_import_differ()) ?? "");
        }
        /// disc/info.txt of the open library as key=value pairs
        public static System.Collections.Generic.Dictionary<string, string> LibraryInfo()
        {
            var d = new System.Collections.Generic.Dictionary<string, string>();
            foreach (var line in (Marshal.PtrToStringUTF8(eng_library_info()) ?? "").Split('\n'))
            {
                int i = line.IndexOf('=');
                if (i > 0) d[line[..i]] = line[(i + 1)..].Trim();
            }
            return d;
        }
#endif

        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] private static extern IntPtr eng_repo_url();
        /// the project's repository (sdk-test\menu\about.h)
        public static string RepoUrl => Marshal.PtrToStringAnsi(eng_repo_url()) ?? "";

        public record PadInfo(string Name, int Kind, bool InUse, int Rumble, int Battery);

        public static System.Collections.Generic.List<PadInfo> Pads()
        {
            var list = new System.Collections.Generic.List<PadInfo>();
            int n = eng_pad_rescan();
            var buf = new byte[256];
            for (int i = 0; i < n; i++)
            {
                if (eng_pad_info(i, buf, buf.Length, out int kind, out int use, out int rumble, out int battery) != 0) continue;
                int len = Array.IndexOf(buf, (byte)0); if (len < 0) len = buf.Length;
                list.Add(new PadInfo(System.Text.Encoding.UTF8.GetString(buf, 0, len), kind, use != 0, rumble, battery));
            }
            return list;
        }

        public static string FilterName(int f) => Marshal.PtrToStringAnsi(eng_filter_name(f)) ?? "";
        public static string Status => Marshal.PtrToStringAnsi(eng_status()) ?? "";
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] private static extern IntPtr eng_recomp_note();
        /// how the running game's code runs ("recompiled, N learned starts" or why not)
        public static string RecompNote => Marshal.PtrToStringAnsi(eng_recomp_note()) ?? "";

        public static string PadsReport()
        {
            var buf = new byte[2048];
            int n = eng_pads_report(buf, buf.Length);
            return System.Text.Encoding.ASCII.GetString(buf, 0, Math.Max(0, Math.Min(n, buf.Length)));
        }
    }
}
