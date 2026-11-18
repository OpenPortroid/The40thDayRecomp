using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Drawing.Text;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace AO40Launcher
{
    enum RowKind
    {
        Choice,
        Slider,
        Text,
        Button,
        Info,
        Bind, // a key binding (or with Pad, a gamepad button's)
        Achievement, // one of the game's achievements (Achievements.cs): nothing to change
    }

    sealed class Row
    {
        public RowKind Kind;
        public string Label;
        public string Desc;
        public string Key;
        // Choice
        public string[] Values;
        public string[] Names;
        public Func<int, string> Name; // instead of Names (text that is not a fixed string)
        public Func<int, string> DropName; // in the open list, instead of Name
        // Slider
        public double Min, Max, Step;
        public Func<double, string> Format;
        // Text
        public int MaxLen = 200;
        public Func<string> Placeholder;
        public TextBox Box;
        // Button
        public Func<string> ButtonText;
        public Action Click;
        // Info
        public Func<string> Text;
        public Func<float> Frac;   // a progress bar under the text (0..1); null: none
        public Func<string> Count; // a counter at the right of the text; null: none
        // Achievement
        public Achievements.Entry Ach;
        // Bind: a gamepad button (Values: the physical controls) instead of keys
        public bool Pad;
        // Choice: Enter or a click opens the list of all the choices
        public bool Drop;
        // Choice: a question before this value is set (null: none)
        public Func<string, Confirm> ConfirmOn;
        // Choice: after the value changed
        public Action Changed;
        // Text: the characters that may be typed (null: any)
        public Func<char, bool> Allow;

        public Func<bool> Visible = () => true;
        public Func<bool> Enabled = () => true;

        // Layout (logical pixels), set by LauncherForm.LayoutRows.
        public float Y, H;

        public string Caption
        {
            get { return L.T(Label); }
        }

        // The name of choice i, translated.
        public string ChoiceName(int i)
        {
            return Name != null ? Name(i) : L.T(Names[i]);
        }

        public bool Selectable
        {
            get { return Kind != RowKind.Info; }
        }
    }

    sealed class Hot
    {
        public RectangleF R;
        public string Id;
        public Action Click;
        public Action<float> Drag;
        public int Row = -1;
    }

    enum UiScreen
    {
        Main,
        Settings,
        Install,
    }

    sealed partial class LauncherForm : Form
    {
        // Logical canvas; everything is drawn in these units and scaled by DPI.
        const float W = 1200, H = 660;
        // Settings screen, as the game's options: the stamp and the sections at the left, the rows on the backdrop,
        // the current row's description on a note at the right, the hints at the bottom right.
        const float SideX = 40, SideW = 224, PanelTop = 48, PanelBottom = 604;
        const float ColX = 300, ColW = 548, RowsTop = 40, RowsBottom = 596;
        const float AsideX = 884, AsideW = 280;
        const float RowH = 40;
        const float ValueW = 210;
        const float InfoCountW = 110, InfoBarH = 14; // an Info row's counter and bar (Row.Count, Row.Frac)

        // Light text on the cover's deep navy (Skin.cs); the accent is its paper grey.
        static readonly Color Amber = Color.FromArgb(224, 220, 212);
        static readonly Color TextLight = Color.FromArgb(222, 214, 206);
        static readonly Color TextDim = Color.FromArgb(170, 152, 142);
        static readonly Color TextOff = Color.FromArgb(116, 96, 88);
        static readonly Color TextBoxBack = Color.FromArgb(30, 13, 11);

        readonly Settings S = new Settings();
        readonly Gamepad pad = new Gamepad();
        readonly Timer timer = new Timer();

        float scale = 1;
        Bitmap bgMainSrc, bgDimSrc, logo;
        bool ClassicStyle { get { return S.Bool("classic_style"); } }
        Font fReading;
        Bitmap bgMain, bgDim;
        FontFamily famCond, famReg;
        Font fLabel, fValue, fDesc, fSmall, fHint, fPlay, fInstall, fBtn, fTab;
        Font fTitle, fTitleSub, fBack, fSection, fLcd, fTiny, fHead, fHero, fNav;
        Font fMenu, fTag, fNoteTitle, fNoteMeta, fGlyph, fHintCaps, fHeadMid, fHeadSmall;
        bool padConnected;

        // The settings' sections in the order of the side list; the achievements are a screen of their own (the main
        // menu's item), not in the list. A hairline in the list after the ones in TabBreaks.
        string[] tabNames = { "DISPLAY", "GAMEPLAY", "MOUSE", "KEYBOARD", "GAMEPAD", "SPLIT-SCREEN", "NETWORK", "VERSION AND FILES", "ADVANCED", "ACHIEVEMENTS" };
        const int AchievementsTab = 9;
        static readonly int[] TabBreaks = { 1, 4, 6 };
        List<Row>[] tabs;
        UiScreen screen = UiScreen.Main;
        int mainSel; // 0 = play, 1 = settings
        int tab;
        int settingsTab; // the last settings section (tab is AchievementsTab while they are shown)
        int sel;
        bool searching;
        string searchLabel = "LOOKING FOR A HOST…"; // the Play button meanwhile
        bool snapshotting;

        readonly List<Hot> hots = new List<Hot>();
        Hot hover, dragging;
        string pressed; // the hot region under a held mouse button, drawn pressed
        bool focusHidden; // the mouse is off the items (or out of the window): the current item is not drawn lit
        Point lastMouse = new Point(-1, -1);
        public bool padInput; // the controller was used last: hints show its buttons, not keys
        string toast;
        bool toastBad;
        DateTime toastUntil;
        string gameExe;
        Manifest.Data manifest;     // versions.json; null until known (or offline)
        Manifest.GameBuild gameNew; // the newer build of the game's branch; null when it is the latest (or unknown)
        Manifest.GameBuild gameTarget; // what the update window installs
        bool updLauncher;           // the update window replaces the launcher (not the game)
        bool updatePrompt;          // the update window is open
        int promptSel;              // in it: 0 = download, 1 = later
        // Debug (--snapshot): versions.json opens the update window but nothing is downloaded.
        public static bool NoAutoUpdate;

        public LauncherForm()
        {
            Text = "Army of Two: The 40th Day Launcher";
            FormBorderStyle = FormBorderStyle.None;
            StartPosition = FormStartPosition.Manual;
            KeyPreview = true;
            DoubleBuffered = true;
            SetStyle(ControlStyles.OptimizedDoubleBuffer | ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint, true);
            BackColor = Color.FromArgb(14, 15, 17);

            using (var g = CreateGraphics())
            {
                scale = g.DpiX / 96f;
            }
            Rectangle wa = Screen.PrimaryScreen.WorkingArea;
            scale = StartScale(scale, wa);
            ClientSize = new Size((int)Math.Round(W * scale), (int)Math.Round(H * scale));
            Location = new Point(wa.X + (wa.Width - Width) / 2, wa.Y + (wa.Height - Height) / 2);

            L.Set(S["language"]);
            LoadResources();
            BuildRows();
            tab = settingsTab = Math.Max(0, Math.Min(AchievementsTab - 1, S.Int("tab")));
            sel = FirstSelectable();
            Installer.AssetsOverride = S["game_data_root"];
            gameExe = Game.Find(S);
            Game.ImportGameSettings(S, gameExe);
            // The launcher always opens on the main screen; without the game files its button reads
            // INSTALL and leads to the installation.
            InitInstall();
            RefreshStats();
            // Back from the game: achievements and the time played may have changed.
            Activated += (s, e) =>
            {
                RefreshStats();
                if (screen == UiScreen.Settings && tab == AchievementsTab)
                {
                    LayoutRows(false);
                }
                Invalidate();
            };

            pad.Pressed += OnPad;
            pad.RawPressed += OnPadRaw;
            timer.Interval = 16;
            timer.Tick += (s, e) =>
            {
                pad.Poll(Form.ActiveForm == this);
                TickCapture();
                if (pad.Connected != padConnected || installing || UpdateBusy)
                {
                    // Installing: the progress bar's stripes move.
                    padConnected = pad.Connected;
                    if (!padConnected)
                    {
                        padInput = false;
                    }
                    Invalidate();
                }
                if (toast != null && DateTime.UtcNow > toastUntil)
                {
                    toast = null;
                    Invalidate();
                }
            };
            timer.Start();
            LayoutRows();
            // After an update the previous launcher may still be exiting: retry for a few seconds.
            Updates.CleanUp();
            if (Updates.LeftOver)
            {
                var clean = new System.Threading.Thread(() =>
                {
                    for (int i = 0; i < 20 && Updates.LeftOver; i++)
                    {
                        System.Threading.Thread.Sleep(500);
                        Updates.CleanUp();
                    }
                });
                clean.IsBackground = true;
                clean.Start();
            }
            CheckForUpdate();
            CheckNotes();
        }

        // Reads versions.json off the UI thread (a local file, --manifest, at once).
        void CheckForUpdate()
        {
            if (Manifest.Source != null && Manifest.Source.IndexOf("://", StringComparison.Ordinal) < 0)
            {
                OnManifest(Manifest.Fetch());
                return;
            }
            var th = new System.Threading.Thread(() =>
            {
                Manifest.Data m = Manifest.Fetch();
                UiDo(() => OnManifest(m));
            });
            th.IsBackground = true;
            th.Start();
        }

        // The launcher first: another version than versions.json's is replaced at once (no question). Then the game.
        void OnManifest(Manifest.Data m)
        {
            if (IsDisposed || Disposing || m == null)
            {
                return; // offline: everything as it is
            }
            manifest = m;
            if (Updates.LauncherMismatch(m))
            {
                if (Updates.AfterUpdate == null)
                {
                    updLauncher = true;
                    updatePrompt = true;
                    if (NoAutoUpdate)
                    {
                        updState = UpdState.Downloading;
                    }
                    else
                    {
                        StartUpdate();
                    }
                    Invalidate();
                    return;
                }
                ShowToast(L.F("The launcher could not update itself to {0}", "v" + m.Launcher.Version), true);
            }
            CheckGame(true);
        }

        // The branch, the newest build of it, and (ask) the question when the game is not that build. LATER keeps the
        // question away (game_update_muted) until the game is the latest again; the ! by the version stays.
        void CheckGame(bool ask)
        {
            gameNew = null;
            if (manifest == null || !Updates.ManagesGame(gameExe))
            {
                RefreshVersionRows();
                return;
            }
            Updates.Installed inst = Updates.InstalledGame();
            Manifest.Branch br = GameBranch();
            if (br == null && manifest.Branches.Count > 0)
            {
                // The first start (or a branch that is gone): the installed build's branch, else by the CPU.
                br = (inst != null ? manifest.Find(inst.Branch) : null) ?? manifest.DefaultBranch();
                if (br != null)
                {
                    S["game_branch"] = br.Id;
                    S.Save();
                }
            }
            RefreshVersionRows();
            Manifest.GameBuild top = br == null ? null : br.Latest;
            if (top == null)
            {
                return;
            }
            bool current = gameExe != null && inst != null && string.Equals(inst.Branch, br.Id, StringComparison.OrdinalIgnoreCase) &&
                !Updates.Newer(top.Version, inst.Version);
            if (current)
            {
                if (S.Bool("game_update_muted"))
                {
                    S["game_update_muted"] = "0";
                    S.Save();
                }
                return;
            }
            gameNew = top;
            // Without the game program there is nothing to start: asked every time.
            if (ask && (gameExe == null || !S.Bool("game_update_muted")))
            {
                OpenGamePrompt(top);
            }
            Invalidate();
        }

        Manifest.Branch GameBranch()
        {
            return manifest == null ? null : manifest.Find(S["game_branch"]);
        }

        void OpenGamePrompt(Manifest.GameBuild b)
        {
            updLauncher = false;
            gameTarget = b;
            updatePrompt = true;
            updState = UpdState.Ask;
            promptSel = 0;
            Invalidate();
        }

        Row branchRow, pickRow;

        bool VersionRowsShown
        {
            get { return manifest != null && manifest.Branches.Count > 0 && Updates.ManagesGame(gameExe); }
        }

        // The branches this CPU runs (and the chosen one, whatever it is) and the chosen branch's versions.
        void RefreshVersionRows()
        {
            if (branchRow == null)
            {
                return;
            }
            var ids = new List<string>();
            if (manifest != null)
            {
                foreach (Manifest.Branch b in manifest.Branches)
                {
                    if (b.Runs || string.Equals(b.Id, S["game_branch"], StringComparison.OrdinalIgnoreCase))
                    {
                        ids.Add(b.Id);
                    }
                }
            }
            branchRow.Values = ids.Count > 0 ? ids.ToArray() : new[] { S["game_branch"] };
            var picks = new List<string> { "" };
            Manifest.Branch br = GameBranch();
            if (br != null)
            {
                picks.AddRange(br.Versions.Select(v => v.Version));
            }
            pickRow.Values = picks.ToArray();
            if (Array.IndexOf(pickRow.Values, S["game_pick"]) < 0)
            {
                S["game_pick"] = "";
            }
            if (screen == UiScreen.Settings)
            {
                LayoutRows(false);
            }
            Invalidate();
        }

        string BranchName(int i)
        {
            Manifest.Branch b = manifest == null ? null : manifest.Find(branchRow.Values[i]);
            if (b == null)
            {
                return branchRow.Values[i].Length > 0 ? branchRow.Values[i] : "—";
            }
            return L.T(b.Name) + (b.Runs ? "" : " " + L.T("(needs AVX2)"));
        }

        string PickName(int i)
        {
            Manifest.Branch br = GameBranch();
            Updates.Installed inst = Updates.InstalledGame();
            Func<string, bool> installed = v => inst != null && br != null &&
                string.Equals(inst.Branch, br.Id, StringComparison.OrdinalIgnoreCase) && Updates.Same(inst.Version, v);
            string v0 = pickRow.Values[i];
            if (v0.Length == 0)
            {
                return br == null || br.Latest == null ? L.T("Latest")
                    : L.F("Latest ({0})", "v" + br.Latest.Version) + (installed(br.Latest.Version) ? " · " + L.T("installed") : "");
            }
            Manifest.GameBuild b = br == null ? null : br.Find(v0);
            return "v" + v0 + (b != null && b.Date.Length > 0 ? " · " + b.Date : "") + (installed(v0) ? " · " + L.T("installed") : "");
        }

        // INSTALL in Advanced: the chosen build and version, in the update window over the main screen.
        void InstallPicked()
        {
            Manifest.Branch br = GameBranch();
            Manifest.GameBuild b = br == null ? null : S["game_pick"].Length > 0 ? br.Find(S["game_pick"]) : br.Latest;
            if (b == null)
            {
                ShowToast(L.T("This build has no versions yet"), true);
                return;
            }
            Updates.Installed inst = Updates.InstalledGame();
            if (gameExe != null && inst != null && string.Equals(inst.Branch, b.Branch, StringComparison.OrdinalIgnoreCase) &&
                Updates.Same(inst.Version, b.Version))
            {
                ShowToast(L.F("{0} is already installed", "v" + b.Version), false);
                return;
            }
            SetScreen(UiScreen.Main);
            OpenGamePrompt(b);
            StartUpdate();
        }

        bool UpdateAvailable
        {
            get { return gameNew != null; }
        }

        // "v0.2 · Main"; null when the game's build is not known.
        string InstalledText()
        {
            Updates.Installed inst = gameExe != null && Updates.ManagesGame(gameExe) ? Updates.InstalledGame() : null;
            if (inst == null)
            {
                return null;
            }
            Manifest.Branch br = manifest == null ? null : manifest.Find(inst.Branch);
            string name = br != null ? br.Name : inst.Branch;
            return "v" + inst.Version + (name.Length > 0 ? " · " + L.T(name) : "");
        }

        // The update window is shown over the main screen only, and not while the game is being installed.
        bool PromptShown
        {
            get { return updatePrompt && screen == UiScreen.Main && !installing; }
        }

        // The update window's state: the question, the download, the installation, or an error.
        public enum UpdState { Ask, Downloading, Installing, Failed }
        UpdState updState;
        long updDone, updTotal;   // download: bytes so far, archive size (-1: unknown)
        double updProgress;       // installation: 0..1
        string updError;
        volatile bool cancelUpdate;
        bool restarting;

        // ------------------------------------------------------------------
        // "What's new": the notes of the release this package is, shown once after an update (the version is
        // kept in seen_version), and again by a click on the version under PLAY.
        bool notesOpen;
        string notesText;      // the release description (markdown); null until loaded
        string notesOf;        // the game version notesText is of
        int notesScroll;       // in lines
        int notesLines;        // wrapped lines in the last frame
        int notesFit;          // lines that fit
        bool notesLoading;

        sealed class NoteRow
        {
            public int Kind;      // -1 empty line, 0 text, 1 heading, 2 bullet
            public string Text;
            public bool Cont;     // a wrapped continuation (no bullet dot)
        }

        bool NotesShown
        {
            get { return notesOpen && notesText != null && screen == UiScreen.Main && !installing && !PromptShown; }
        }

        // The installed game build's version, whose release the notes are of; null when unknown.
        static string NotesVersion
        {
            get
            {
                Updates.Installed inst = Updates.InstalledGame();
                return inst == null ? null : inst.Version;
            }
        }

        // After an update (the game's version differs from the one last seen): fetches the notes off the UI thread.
        // A fresh install, offline or a release without a description just marks the version as seen / waits.
        void CheckNotes()
        {
            if (NotesVersion == null || S["seen_version"] == NotesVersion)
            {
                return;
            }
            if (S["seen_version"] == "" && !Installed)
            {
                MarkSeen();
                return;
            }
            LoadNotes(true);
        }

        void MarkSeen()
        {
            S["seen_version"] = NotesVersion ?? "";
            S.Save();
        }

        void LoadNotes(bool auto)
        {
            string version = NotesVersion;
            if (notesLoading || version == null)
            {
                return;
            }
            if (notesText != null && notesOf == version)
            {
                OpenNotes();
                return;
            }
            notesLoading = true;
            var th = new System.Threading.Thread(() =>
            {
                string notes = Updates.NotesFor(version);
                UiDo(() =>
                {
                    notesLoading = false;
                    if (notes == null)
                    {
                        if (!auto)
                        {
                            ShowToast(L.T("Could not load the release notes"), true);
                        }
                        return; // offline: asked again on the next start
                    }
                    notes = notes.Trim();
                    if (notes.Length == 0)
                    {
                        if (auto)
                        {
                            MarkSeen();
                        }
                        else
                        {
                            ShowToast(L.T("This release has no notes"), true);
                        }
                        return;
                    }
                    notesText = notes;
                    notesOf = version;
                    OpenNotes();
                });
            });
            th.IsBackground = true;
            th.Start();
        }

        void OpenNotes()
        {
            notesOpen = true;
            notesScroll = 0;
            if (S["seen_version"] != NotesVersion)
            {
                MarkSeen();
            }
            Invalidate();
        }

        void CloseNotes()
        {
            notesOpen = false;
            Invalidate();
        }

        void ScrollNotes(int lines)
        {
            notesScroll = Math.Max(0, Math.Min(Math.Max(0, notesLines - notesFit), notesScroll + lines));
            Invalidate();
        }

        // Keys of the notes window; false for a key it does not use.
        bool NotesKey(Keys key)
        {
            switch (key)
            {
                case Keys.Enter:
                case Keys.Space:
                case Keys.Escape:
                    CloseNotes();
                    return true;
                case Keys.Up: ScrollNotes(-2); return true;
                case Keys.Down: ScrollNotes(2); return true;
                case Keys.PageUp: ScrollNotes(-notesFit + 1); return true;
                case Keys.PageDown: ScrollNotes(notesFit - 1); return true;
                case Keys.Home: ScrollNotes(-100000); return true;
                case Keys.End: ScrollNotes(100000); return true;
            }
            return true; // modal
        }

        // The markdown of a release description as plain lines: kind 1 heading, 2 bullet, 0 text.
        static List<KeyValuePair<int, string>> NoteLines(string md)
        {
            var list = new List<KeyValuePair<int, string>>();
            foreach (string raw in md.Replace("\r", "").Split('\n'))
            {
                string t = raw.TrimEnd();
                int kind = 0;
                if (t.TrimStart().StartsWith("#"))
                {
                    kind = 1;
                    t = t.TrimStart().TrimStart('#').Trim();
                }
                else if (t.TrimStart().StartsWith("- ") || t.TrimStart().StartsWith("* "))
                {
                    kind = 2;
                    t = t.TrimStart().Substring(2);
                }
                t = System.Text.RegularExpressions.Regex.Replace(t, @"\[([^\]]*)\]\([^)]*\)", "$1");
                t = t.Replace("**", "").Replace("__", "").Replace("`", "");
                list.Add(new KeyValuePair<int, string>(kind, t.Trim()));
            }
            return list;
        }

        void DrawNotes(Graphics g)
        {
            Fill(g, Color.FromArgb(170, InkDeep), new RectangleF(0, 0, W, H));
            var box = new RectangleF((W - 640) / 2, 70, 640, 520);
            Panel(g, box, true);
            Caps(g, Sentence(L.T("WHAT'S NEW")) + "  ·  v" + (notesOf ?? ""), fTitle, PaperHi, new RectangleF(box.X, box.Y + 22, box.Width, 22), 2.4f);
            Line(g, Hairline, box.X + 30, box.Y + 58.5f, box.Right - 30, box.Y + 58.5f);

            var body = new RectangleF(box.X + 36, box.Y + 74, box.Width - 72, box.Height - 74 - 84);
            float lh = fLabel.GetHeight(g) + 4;
            notesFit = Math.Max(1, (int)(body.Height / lh));
            var wrapped = new List<NoteRow>();
            foreach (var l in NoteLines(notesText))
            {
                if (l.Value.Length == 0)
                {
                    if (wrapped.Count > 0 && wrapped[wrapped.Count - 1].Kind >= 0)
                    {
                        wrapped.Add(new NoteRow { Kind = -1 }); // one gap, none at the start
                    }
                    continue;
                }
                float indent = l.Key == 2 ? 18 : 0;
                Font f = l.Key == 1 ? fLabel : fSmall;
                string line = "";
                bool cont = false;
                foreach (string word in l.Value.Split(' '))
                {
                    string next = line.Length == 0 ? word : line + " " + word;
                    if (line.Length > 0 && g.MeasureString(next, f).Width > body.Width - indent)
                    {
                        wrapped.Add(new NoteRow { Kind = l.Key, Text = line, Cont = cont });
                        cont = true;
                        line = word;
                    }
                    else
                    {
                        line = next;
                    }
                }
                wrapped.Add(new NoteRow { Kind = l.Key, Text = line, Cont = cont });
            }
            notesLines = wrapped.Count;
            notesScroll = Math.Max(0, Math.Min(Math.Max(0, notesLines - notesFit), notesScroll));

            var oldClip = g.Clip;
            g.SetClip(body);
            for (int i = 0; i < wrapped.Count; i++)
            {
                int row = i - notesScroll;
                NoteRow nr = wrapped[i];
                if (row < 0 || row >= notesFit || nr.Kind < 0)
                {
                    continue;
                }
                float y = body.Y + row * lh;
                if (nr.Kind == 2)
                {
                    if (!nr.Cont)
                    {
                        Fill(g, Paper, new RectangleF(body.X + 3, y + lh / 2 - 3, 4, 4));
                    }
                    DrawText(g, nr.Text, fSmall, TextLight, new RectangleF(body.X + 18, y, body.Width - 18, lh + 2), new StringFormat());
                }
                else
                {
                    DrawText(g, nr.Text, nr.Kind == 1 ? fLabel : fSmall, nr.Kind == 1 ? PaperHi : TextLight,
                        new RectangleF(body.X, y, body.Width, lh + 2), new StringFormat());
                }
            }
            g.Clip = oldClip;
            if (notesLines > notesFit)
            {
                float th = Math.Max(24, body.Height * notesFit / notesLines);
                float ty = body.Y + (body.Height - th) * notesScroll / Math.Max(1, notesLines - notesFit);
                Fill(g, Color.FromArgb(70, 255, 255, 255), new RectangleF(box.Right - 22, ty, 3, th));
            }

            var close = new RectangleF(box.X + (box.Width - 180) / 2, box.Bottom - 64, 180, 42);
            FlatButton(g, close, L.T("CLOSE"), fBtn, true, true, false);
            AddHot(close, "notes_close", CloseNotes);
        }

        bool UpdateBusy
        {
            get { return updatePrompt && (updState == UpdState.Downloading || updState == UpdState.Installing); }
        }

        // The update window's download: the launcher of versions.json, or gameTarget. The folder must be writable;
        // otherwise (or when the game is running) the window says so.
        void StartUpdate()
        {
            if (!Updates.CanWriteDir())
            {
                updState = UpdState.Failed;
                updError = L.T("The launcher's folder is read-only. Move the game to a folder you can write to.");
                Invalidate();
                return;
            }
            if (!updLauncher && Game.IsRunning())
            {
                updState = UpdState.Failed;
                updError = L.T("Close the game first.");
                Invalidate();
                return;
            }
            updState = UpdState.Downloading;
            updDone = 0;
            updTotal = -1;
            updProgress = 0;
            updError = null;
            cancelUpdate = false;
            bool launcher = updLauncher;
            Manifest.LauncherBuild lb = manifest.Launcher;
            Manifest.GameBuild gb = gameTarget;
            var th = new System.Threading.Thread(() =>
            {
                string error = null;
                bool cancelled = false;
                Action<long, long> dl = (done, total) =>
                {
                    System.Threading.Interlocked.Exchange(ref updDone, done);
                    System.Threading.Interlocked.Exchange(ref updTotal, total);
                };
                try
                {
                    if (launcher)
                    {
                        Updates.UpdateLauncher(lb, dl, () => cancelUpdate);
                    }
                    else
                    {
                        string zip = Updates.DownloadGame(gb, dl, () => cancelUpdate);
                        UiDo(() => updState = UpdState.Installing);
                        Updates.InstallGame(gb, zip, p => updProgress = p);
                    }
                }
                catch (OperationCanceledException)
                {
                    cancelled = true;
                }
                catch (Exception ex)
                {
                    error = ex.Message;
                }
                UiDo(() => FinishUpdate(error, cancelled));
            });
            th.IsBackground = true;
            th.Start();
        }

        void UiDo(Action a)
        {
            try
            {
                BeginInvoke(a);
            }
            catch (InvalidOperationException)
            {
                // The form was closed meanwhile.
            }
        }

        void FinishUpdate(string error, bool cancelled)
        {
            if (cancelled)
            {
                Updates.CleanUp();
                updState = UpdState.Ask;
                updatePrompt = false;
                ShowToast(L.T("Update cancelled"), true);
                AfterLauncherStep();
                return;
            }
            if (error != null)
            {
                updState = UpdState.Failed;
                updError = error;
                promptSel = 0;
                Invalidate();
                return;
            }
            if (updLauncher)
            {
                // The new launcher takes over; it removes the old one and update.tmp when it starts.
                restarting = true;
                try
                {
                    System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(Application.ExecutablePath,
                        "--after-update=" + manifest.Launcher.Version)
                    {
                        WorkingDirectory = Updates.Dir,
                        UseShellExecute = false,
                    });
                }
                catch (Exception ex)
                {
                    restarting = false;
                    ShowToast(L.F("Updated to {0}. Start the launcher again: {1}", "v" + manifest.Launcher.Version, ex.Message), true);
                    updatePrompt = false;
                    return;
                }
                Close();
                return;
            }
            // The game: a build that is not its branch's latest was chosen by hand (an older one), so no question
            // about it; the latest clears it.
            Manifest.Branch br = manifest.Find(gameTarget.Branch);
            S["game_branch"] = gameTarget.Branch;
            S["game_update_muted"] = br != null && br.Latest != null && Updates.Newer(br.Latest.Version, gameTarget.Version) ? "1" : "0";
            S.Save();
            updatePrompt = false;
            updState = UpdState.Ask;
            gameExe = Game.Find(S);
            Game.ImportGameSettings(S, gameExe);
            InitInstall();
            RefreshStats();
            CheckGame(false);
            ShowToast(L.F("Game updated to {0}", "v" + gameTarget.Version), false);
            notesText = null;
            CheckNotes();
            Invalidate();
        }

        // The launcher's own update is over (done elsewhere, cancelled or given up): on to the game.
        void AfterLauncherStep()
        {
            if (updLauncher)
            {
                updLauncher = false;
                CheckGame(true);
            }
        }

        void ClosePrompt()
        {
            if (UpdateBusy)
            {
                if (updState == UpdState.Downloading)
                {
                    cancelUpdate = true; // the download thread stops and closes the window
                }
                return;
            }
            // LATER to the game's update: not asked again until the game is the latest of its branch.
            if (!updLauncher && updState == UpdState.Ask && gameExe != null)
            {
                S["game_update_muted"] = "1";
                S.Save();
            }
            updatePrompt = false;
            updState = UpdState.Ask;
            AfterLauncherStep();
            Invalidate();
        }

        void PromptActivate()
        {
            if (UpdateBusy)
            {
                ClosePrompt(); // the only button while downloading: CANCEL
            }
            else if (promptSel == 0)
            {
                StartUpdate();
            }
            else
            {
                ClosePrompt();
            }
        }

        // Debug (--snapshot with --notes-file): the "what's new" window.
        public void SnapshotNotes()
        {
            notesOf = NotesVersion ?? "0.1";
            notesText = Updates.NotesFor(notesOf) ?? "";
            notesOpen = true;
            updatePrompt = false;
        }

        // Debug (--snapshot with --manifest): the update window in a given state.
        public void SnapshotUpdate(UpdState st, double p)
        {
            if (!updatePrompt)
            {
                return;
            }
            updState = st;
            updTotal = updLauncher ? 1 << 20 : 34 << 20;
            updDone = (long)(updTotal * p);
            updProgress = p;
            updError = st == UpdState.Failed ? "The remote server returned an error: (404) Not Found." : null;
        }

        public bool SnapshotDrop; // --drop: the current row's list open

        public string SnapshotHover;

        public void Snapshot(string path, int t, int s, UiScreen scr, string ask = null)
        {
            IntPtr h = Handle;
            snapshotting = true;
            tab = Math.Max(0, Math.Min(tabs.Length - 1, t));
            screen = scr;
            sel = s;
            instSel = s;
            if (scr == UiScreen.Settings && tabNames[tab] == "NETWORK")
            {
                NatCheck.Wait(15000); // the connection check's result, not "Checking…"
            }
            LayoutRows();
            if (SnapshotHover != null)
            {
                hover = new Hot { Id = SnapshotHover };
            }
            if (scr == UiScreen.Main)
            {
                ServerStatus.CheckNow();
            }
            if (ask != null)
            {
                SnapshotAsk(ask);
            }
            if (SnapshotDrop && SelectedRow() != null && SelectedRow().Drop)
            {
                OpenDrop(SelectedRow());
            }
            using (var bmp = new Bitmap(ClientSize.Width, ClientSize.Height))
            {
                DrawToBitmap(bmp, new Rectangle(Point.Empty, ClientSize));
                bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png);
            }
        }

        // Average time of one full repaint of each screen, in ms (debug: --bench=<file>).
        public void Bench(string path)
        {
            IntPtr h = Handle;
            snapshotting = true;
            var lines = new List<string>();
            using (var bmp = new Bitmap(ClientSize.Width, ClientSize.Height))
            {
                foreach (UiScreen scr in new[] { UiScreen.Main, UiScreen.Settings, UiScreen.Install })
                {
                    screen = scr;
                    tab = 0;
                    LayoutRows();
                    var clip = new Rectangle(Point.Empty, ClientSize);
                    using (Graphics g = Graphics.FromImage(bmp))
                    {
                        OnPaint(new PaintEventArgs(g, clip)); // warm-up: backdrops, caches
                    }
                    const int n = 40;
                    var sw = System.Diagnostics.Stopwatch.StartNew();
                    for (int i = 0; i < n; i++)
                    {
                        using (Graphics g = Graphics.FromImage(bmp))
                        {
                            OnPaint(new PaintEventArgs(g, clip));
                        }
                    }
                    lines.Add(string.Format(CultureInfo.InvariantCulture, "{0}: {1:0.00} ms", scr, sw.Elapsed.TotalMilliseconds / n));
                }
            }
            File.WriteAllLines(path, lines);
        }

        protected override CreateParams CreateParams
        {
            get
            {
                CreateParams cp = base.CreateParams;
                cp.ClassStyle |= 0x20000; // CS_DROPSHADOW
                cp.Style |= 0x20000;      // WS_MINIMIZEBOX: minimize/restore from the taskbar
                return cp;
            }
        }

        protected override void OnShown(EventArgs e)
        {
            base.OnShown(e);
            ActiveControl = null;
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            if (!restarting && updatePrompt && updState == UpdState.Installing)
            {
                // Files are being replaced: closing now would leave a half-updated package.
                e.Cancel = true;
                return;
            }
            cancelInstall = true;
            cancelUpdate = true;
            S["tab"] = settingsTab.ToString(CultureInfo.InvariantCulture);
            S.Save();
            base.OnFormClosing(e);
        }

        // ------------------------------------------------------------------
        // Resources

        // The logo over the buttons: width, gap above the panel (negative: over its top edge), left / center /
        // right, the art's fade under it (height, alpha at its middle). Debug: --logo-* and --fade* change them.
        internal static float LogoWidth = 340, LogoGap = 14, LogoFade = 190;
        internal static int LogoFadeMid = 150;
        internal static string LogoAlign = "center";
        internal static string LogoFile;

        static Bitmap Res(string name)
        {
            if (name == "logo.png" && LogoFile != null)
            {
                return new Bitmap(LogoFile);
            }
            Stream st = Assembly.GetExecutingAssembly().GetManifestResourceStream("AO40Launcher." + name);
            return st == null ? null : new Bitmap(st);
        }

        static FontFamily Family(params string[] names)
        {
            foreach (string n in names)
            {
                try
                {
                    return new FontFamily(n);
                }
                catch (ArgumentException)
                {
                }
            }
            return FontFamily.GenericSansSerif;
        }

        void LoadResources()
        {
            bgMainSrc = Res("bg.jpg");
            bgDimSrc = Res("bg_dim.jpg");
            logo = Res("logo.png");
            Stream ico = Assembly.GetExecutingAssembly().GetManifestResourceStream("AO40Launcher.app.ico");
            if (ico != null)
            {
                Icon = new Icon(ico);
            }

            // The game's menus: condensed industrial capitals (Bahnschrift, in Windows 10 and 11, close to the game's
            // United Sans), labels in the condensed face, descriptions in Segoe UI.
            famCaps = Family("Bahnschrift SemiBold Condensed", "Segoe UI Semibold", "Arial");
            famCond = Family("Bahnschrift Condensed", "Bahnschrift", "Segoe UI", "Arial");
            famReg = Family("Segoe UI", "Arial");
            famLcd = famReg;
            fLabel = new Font(famCond, 18f, FontStyle.Regular, GraphicsUnit.Pixel);
            fReading = new Font(Family("Bahnschrift", "Segoe UI", "Arial"), 16f, FontStyle.Regular, GraphicsUnit.Pixel);
            fValue = new Font(famCaps, 16f, FontStyle.Regular, GraphicsUnit.Pixel);
            fHead = new Font(famCaps, 34f, FontStyle.Regular, GraphicsUnit.Pixel);
            fHero = new Font(famCaps, 28f, FontStyle.Regular, GraphicsUnit.Pixel);
            fNav = new Font(famCaps, 19f, FontStyle.Regular, GraphicsUnit.Pixel);
            fDesc = new Font(famReg, 14f, FontStyle.Regular, GraphicsUnit.Pixel);
            fSmall = new Font(famReg, 12.5f, FontStyle.Regular, GraphicsUnit.Pixel);
            fHint = new Font(famReg, 13f, FontStyle.Regular, GraphicsUnit.Pixel);
            fPlay = new Font(famCaps, 44f, FontStyle.Regular, GraphicsUnit.Pixel);
            fInstall = new Font(famCaps, 20f, FontStyle.Regular, GraphicsUnit.Pixel);
            fBtn = new Font(famCaps, 16f, FontStyle.Regular, GraphicsUnit.Pixel);
            fTab = new Font(famCaps, 15f, FontStyle.Regular, GraphicsUnit.Pixel);
            fTitle = new Font(famCaps, 18f, FontStyle.Regular, GraphicsUnit.Pixel);
            fTitleSub = new Font(famReg, 13f, FontStyle.Regular, GraphicsUnit.Pixel);
            fBack = new Font(famCaps, 12f, FontStyle.Regular, GraphicsUnit.Pixel);
            fSection = new Font(famCaps, 12.5f, FontStyle.Regular, GraphicsUnit.Pixel);
            fLcd = new Font(famReg, 12.5f, FontStyle.Regular, GraphicsUnit.Pixel);
            fTiny = new Font(famReg, 12f, FontStyle.Regular, GraphicsUnit.Pixel);
            fMenu = new Font(famCaps, 22f, FontStyle.Regular, GraphicsUnit.Pixel);
            fTag = new Font(famCaps, 15f, FontStyle.Regular, GraphicsUnit.Pixel);
            fNoteTitle = new Font(famCaps, 20f, FontStyle.Regular, GraphicsUnit.Pixel);
            fNoteMeta = new Font(famCond, 13.5f, FontStyle.Regular, GraphicsUnit.Pixel);
            fGlyph = new Font(famCaps, 12.5f, FontStyle.Bold, GraphicsUnit.Pixel);
            fHintCaps = new Font(famCaps, 15f, FontStyle.Regular, GraphicsUnit.Pixel);
            fHeadMid = new Font(famCaps, 27f, FontStyle.Regular, GraphicsUnit.Pixel);
            fHeadSmall = new Font(famCaps, 22f, FontStyle.Regular, GraphicsUnit.Pixel);
            LoadSkin();
        }

        // ------------------------------------------------------------------
        // Rows

        static Row Toggle(string label, string key, string desc, string off = "OFF", string on = "ON")
        {
            return new Row { Kind = RowKind.Choice, Label = label, Key = key, Desc = desc, Values = new[] { "0", "1" }, Names = new[] { off, on } };
        }

        void BuildRows()
        {
            // Graphics
            var sizes = new List<string> { "1280x720", "1366x768", "1600x900", "1920x1080", "2560x1440", "3840x2160" };
            int maxW = Screen.AllScreens.Max(sc => sc.Bounds.Width);
            int maxH = Screen.AllScreens.Max(sc => sc.Bounds.Height);
            sizes = sizes.Where(sz =>
            {
                int w, h;
                Game.ParseSize(sz, out w, out h);
                return w <= maxW && h <= maxH;
            }).ToList();
            if (sizes.Count == 0)
            {
                sizes.Add("1280x720");
            }
            if (!sizes.Contains(S["window_size"]))
            {
                S["window_size"] = sizes.Contains("1920x1080") ? "1920x1080" : sizes[sizes.Count - 1];
            }

            var monValues = new List<string> { "0" };
            Screen[] screens = Screen.AllScreens;
            if (screens.Length > 1)
            {
                for (int i = 0; i < screens.Length; i++)
                {
                    monValues.Add((i + 1).ToString(CultureInfo.InvariantCulture));
                }
            }
            Func<int, string> monName = i => i == 0 ? L.T("PRIMARY")
                : string.Format("{0}: {1}×{2}{3}", i, screens[i - 1].Bounds.Width, screens[i - 1].Bounds.Height,
                    screens[i - 1].Primary ? L.T(" (primary)") : "");
            if (!monValues.Contains(S["monitor"]))
            {
                S["monitor"] = "0";
            }

            var graphics = new List<Row>
            {
                new Row
                {
                    Kind = RowKind.Choice, Label = "Display mode", Key = "fullscreen",
                    Values = new[] { "1", "0" }, Names = new[] { "FULLSCREEN", "WINDOWED" },
                    Desc = "Fullscreen is a borderless window covering the monitor; the desktop mode is not switched. " +
                           "A 16:9 picture is letterboxed with black bars."
                },
                new Row
                {
                    Kind = RowKind.Choice, Label = "Window size", Key = "window_size",
                    Values = sizes.ToArray(), Names = sizes.Select(sz => sz.Replace("x", "×")).ToArray(),
                    Enabled = () => !S.Bool("fullscreen"),
                    Desc = "Window size in screen pixels (windowed mode only). " +
                           "The game shrinks a window that does not fit the monitor's work area."
                },
                new Row
                {
                    Kind = RowKind.Choice, Label = "Monitor", Key = "monitor",
                    Values = monValues.ToArray(), Name = monName,
                    Enabled = () => monValues.Count > 1,
                    Desc = "Which monitor the game opens on."
                },
                new Row
                {
                    Kind = RowKind.Choice, Label = "Aspect ratio", Key = "aspect_ratio",
                    Values = new[] { "auto", "5:4", "4:3", "3:2", "16:10", "16:9", "2:1", "21:9", "32:9" },
                    Names = new[] { "AUTO", "5:4", "4:3", "3:2", "16:10", "16:9", "2:1", "21:9", "32:9" },
                    Desc = "Shape of the picture. Auto follows the window (the monitor in fullscreen), " +
                           "with no black bars. 16:9 is what the console had."
                },
                new Row
                {
                    Kind = RowKind.Choice, Label = "Render resolution", Key = "render_scale",
                    Values = new[] { "1", "1.25", "1.5", "2", "2.5", "3", "4" },
                    Names = new[] { "1280×720  (1×)", "1600×900  (1.25×)", "1920×1080  (1.5×)", "2560×1440  (2×)",
                                    "3200×1800  (2.5×)", "3840×2160  (3×)", "5120×2880  (4×)" },
                    Desc = "Internal resolution the game is rendered at (the console original is 720p). " +
                           "1.5× is exactly Full HD, pixel for pixel on a 1920×1080 monitor; 2× is sharper and smoother but heavier. " +
                           "Use 1× on a weak graphics card; 3× and 4× are for powerful ones."
                },
                new Row
                {
                    Kind = RowKind.Choice, Label = "FPS limit", Key = "fps",
                    Values = new[] { "30", "60", "75", "90", "120", "144", "165", "240" },
                    Names = new[] { "30", "60", "75", "90", "120", "144", "165", "240" },
                    Desc = "Maximum frame rate; the speed of the game itself does not depend on it. " +
                           "60 is the most tested option; above ~150 FPS the processor is usually the limit."
                },
                new Row
                {
                    Kind = RowKind.Choice, Label = "FPS counter", Key = "fps_overlay",
                    Values = new[] { "0", "1", "2" }, Names = new[] { "OFF", "FPS", "DETAILED" },
                    Desc = "Frame rate in the corner of the screen. Detailed adds frame time, graphics card load and temperature, " +
                           "processor load, video and system memory. F2 switches it in the game."
                },
            };

            // Controls
            Func<double, string> times = v => v.ToString("0.00", CultureInfo.InvariantCulture);
            var controls = new List<Row>
            {
                Toggle("Mouse aiming", "mouse_aim",
                    "The mouse turns the camera directly, like in PC shooters. When off, the mouse acts as the gamepad's right stick."),
                new Row
                {
                    Kind = RowKind.Slider, Label = "Mouse sensitivity", Key = "mouse_sens", Min = 0.25, Max = 8, Step = 0.25,
                    Format = times, Enabled = () => S.Bool("mouse_aim"),
                    Desc = "How fast the mouse turns the camera. 1.0 is 0.022° per mouse count (as in Source/Quake); the default is 2.0."
                },
                new Row
                {
                    Kind = RowKind.Slider, Label = "Sensitivity when aiming", Key = "mouse_zoom", Min = 0.25, Max = 2, Step = 0.05,
                    Format = times, Enabled = () => S.Bool("mouse_aim"),
                    Desc = "Multiplier while aiming (right button, scopes). Turning already accounts for zoom; 1.0 feels the same as unaimed."
                },
                Toggle("Invert Y axis", "invert_y", "Mouse up looks down (on top of the inversion setting in the game itself)."),
                new Row
                {
                    Kind = RowKind.Slider, Label = "Mouse in vehicles and turrets", Key = "stick_sens", Min = 0.25, Max = 3, Step = 0.05,
                    Format = times,
                    Desc = "Where the camera cannot be turned directly (turrets, vehicles, menus, online co-op) the mouse acts as the right stick; this is its sensitivity."
                },
            };

            // Network
            var online = new List<Row>
            {
                new Row
                {
                    Kind = RowKind.Text, Label = "Player name", Key = "gamertag", MaxLen = Nicks.MaxLen, Allow = Nicks.Allowed,
                    Placeholder = () => Nicks.Sanitize(Environment.MachineName),
                    Desc = "Your name: Latin letters, digits, _ and - (up to 15). On the OpenPortroid server it is yours alone: " +
                           "the first to take it keeps it (it is freed after 180 days unused), and friends find you by it. Empty: the computer's name."
                },
                new Row
                {
                    Kind = RowKind.Info,
                    Visible = () => S["net_mode"] == "openportroid",
                    Text = NickStateText
                },
                new Row
                {
                    Kind = RowKind.Button, Label = "Player key", ButtonText = () => "COPY",
                    Visible = () => S["net_mode"] == "openportroid",
                    Click = () =>
                    {
                        try
                        {
                            Clipboard.SetText(Nicks.Key(S));
                            ShowToast(L.T("Key copied. Keep it secret: it owns your name"), false);
                        }
                        catch
                        {
                            ShowToast(L.T("Could not copy the key"), true);
                        }
                    },
                    Desc = "The key is your account on the OpenPortroid server, without a password: whoever has it owns your name. " +
                           "Copy it to move your name to another PC or to keep it safe. Do not give it to anyone."
                },
                new Row
                {
                    Kind = RowKind.Button, Label = "Load a key", ButtonText = () => "PASTE",
                    Visible = () => S["net_mode"] == "openportroid",
                    Click = () =>
                    {
                        string k = "";
                        try
                        {
                            k = (Clipboard.GetText() ?? "").Trim().ToLowerInvariant();
                        }
                        catch
                        {
                        }
                        if (!Nicks.ValidKey(k))
                        {
                            ShowToast(L.T("The clipboard has no key (32 characters 0-9, a-f)"), true);
                            return;
                        }
                        if (k == Nicks.Key(S))
                        {
                            ShowToast(L.T("This key is already in use"), false);
                            return;
                        }
                        S["op_key"] = k;
                        S.Save();
                        Nicks.Recheck();
                        Invalidate();
                        ShowToast(L.T("Key loaded: your name is now the one claimed with it"), false);
                    },
                    Desc = "Takes a key copied on another PC from the clipboard: your name comes with it. " +
                           "The current key is replaced - copy it first if its name matters."
                },
                new Row
                {
                    Kind = RowKind.Choice, Label = "Network", Key = "net_mode",
                    Values = Game.SteamAvailable ? new[] { "openportroid", "steam" } : new[] { "openportroid" },
                    Names = Game.SteamAvailable ? new[] { "OPENPORTROID", "STEAM" } : new[] { "OPENPORTROID" },
                    Desc = Game.SteamAvailable
                        ? "OpenPortroid: play with anyone on the internet through the OpenPortroid server, no VPN or open ports. Steam: Steam friends and lobbies through Steam (Steam must be running), and the local network."
                        : "OpenPortroid: play with anyone on the internet through the OpenPortroid server, no VPN or open ports. Steam is not available yet."
                },
                new Row
                {
                    Kind = RowKind.Text, Label = "Host IP", Key = "host_ip", MaxLen = 64,
                    Visible = () => S["net_mode"] == "lan" || S["net_mode"] == "steam",
                    Placeholder = () => L.T("auto"),
                    Desc = "Leave empty: the host is found automatically on the local network or Radmin VPN. " +
                           "Enter an address only if the host is not found, for example over the internet."
                },
                new Row
                {
                    Kind = RowKind.Button, Label = "Windows Firewall", ButtonText = () => "ALLOW",
                    Click = Firewall,
                    Desc = "Allow incoming connections to the game on every network type (Windows treats Radmin as public). " +
                           "Needs administrator rights: Windows will ask to confirm. Done once on both PCs."
                },
                new Row
                {
                    Kind = RowKind.Info,
                    Visible = () => S["net_mode"] == "lan" || S["net_mode"] == "steam",
                    Text = () => L.T("The role is chosen automatically: on Play the launcher looks for a host on the local network. If one is " +
                                     "found you join it, otherwise you become the host. The second player presses Play a few seconds after " +
                                     "the first player's game has started. Then, in the game: Campaign → Online Private Co-op (the host invites, " +
                                     "the partner accepts with F6) or Online Public Co-op.")
                },
            };

            // The network mode first: the rows under it depend on it.
            Row netRow = online.First(r => r.Key == "net_mode");
            online.Remove(netRow);
            online.Insert(0, netRow);
            // Under it, whether OpenPortroid suits this PC (NatCheck): NAT type and the server's ping.
            online.Insert(1, new Row
            {
                Kind = RowKind.Info,
                Text = () =>
                {
                    bool running;
                    var r = NatCheck.Get(RedrawLater, out running);
                    return NatCheck.Text(r, running);
                }
            });
            online.Insert(2, new Row
            {
                Kind = RowKind.Button, Label = "Connection check", ButtonText = () => "CHECK",
                Click = () =>
                {
                    NatCheck.Recheck(RedrawLater);
                    Invalidate();
                },
                Desc = "Finds out whether your router lets the game go straight to the partner (NAT) and measures the ping to " +
                       "the OpenPortroid server, which carries the game when it cannot go straight. Asks two public STUN " +
                       "servers (Cloudflare, Google) for your address as they see it."
            });

            // Extras
            // The game's build (versions.json): the rows show once the file is read and the game is the package
            // next to the launcher.
            branchRow = new Row
            {
                Kind = RowKind.Choice, Label = "Game build", Key = "game_branch", Drop = true,
                Values = new[] { "" }, Name = i => BranchName(i),
                Visible = () => VersionRowsShown,
                Changed = () =>
                {
                    S["game_pick"] = "";
                    RefreshVersionRows();
                },
                Desc = "Which build of the game to install. Main needs a processor with AVX2; AVX1 runs on older " +
                       "processors (the launcher picks it by itself on the first start); Experimental gets changes first."
            };
            pickRow = new Row
            {
                Kind = RowKind.Choice, Label = "Game version", Key = "game_pick", Drop = true,
                Values = new[] { "" }, Name = i => PickName(i),
                Visible = () => VersionRowsShown,
                Desc = "The version of the build to install: the latest, or an older one to go back to. " +
                       "An older one is not offered for updating; the ! by the version still shows the newer one."
            };
            var extras = new List<Row>
            {
                new Row
                {
                    Kind = RowKind.Info,
                    Text = () => L.F("Launcher {0}", "v" + Updates.Current) + "   ·   " + L.T("Game") + " " +
                        (InstalledText() ?? L.T("version unknown")) + (UpdateAvailable ? "   ·   " + L.F("! {0} is out", "v" + gameNew.Version) : "")
                },
                branchRow,
                pickRow,
                new Row
                {
                    Kind = RowKind.Button, Label = "Install the chosen version", ButtonText = () => "INSTALL",
                    Visible = () => VersionRowsShown, Click = InstallPicked,
                    Desc = "Download the build and version chosen above and install it over the game program. " +
                           "Game files from your disc, settings and saves are kept."
                },
                new Row
                {
                    Kind = RowKind.Button, Label = "Game folder", ButtonText = () => "OPEN",
                    Click = () =>
                    {
                        if (gameExe != null)
                        {
                            Game.OpenFolder(Path.GetDirectoryName(gameExe));
                        }
                        else
                        {
                            ShowToast(L.T("Game not found"), true);
                        }
                    },
                    Desc = "Open the game folder in Explorer (logs, settings, shader cache)."
                },
                new Row
                {
                    Kind = RowKind.Button, Label = "Saves", ButtonText = () => "OPEN",
                    Click = () =>
                    {
                        string dir = UserData.Root;
                        if (Directory.Exists(dir))
                        {
                            Game.OpenFolder(dir);
                        }
                        else
                        {
                            ShowToast(L.F("No saves yet: {0}", dir), true);
                        }
                    },
                    Desc = "The folder of the saves and achievements (Documents\\ao40recomp)."
                },
                new Row
                {
                    Kind = RowKind.Button, Label = "Game files and DLC", ButtonText = () => "INSTALL",
                    Click = () => SetScreen(UiScreen.Install),
                    Desc = "Install the game from your own disc image, or add downloadable content (DLC)."
                },
                new Row
                {
                    Kind = RowKind.Button, Label = "Uninstall the game", ButtonText = () => "UNINSTALL",
                    Click = Uninstall, Enabled = () => anyInstalled,
                    Desc = "Delete the installed game files (the assets folder). Saves are kept unless you choose otherwise."
                },
                new Row
                {
                    Kind = RowKind.Button, Label = "Game path", ButtonText = () => "CHANGE",
                    Click = () => BrowseGame(),
                    Desc = "Point to ao40recomp.exe by hand if the launcher is not in the game folder."
                },
            };

            // The game: its language, the cutscenes, the cheat.
            var game = new List<Row>
            {
                new Row
                {
                    Kind = RowKind.Choice, Label = "Language", Key = "language",
                    Values = new[] { "auto", "en", "ru", "fr", "de", "es", "it" },
                    Names = new[] { "AUTO", "ENGLISH", "РУССКИЙ", "FRANÇAIS", "DEUTSCH", "ESPAÑOL", "ITALIANO" },
                    Desc = "Language of the game and this launcher. Auto follows the language of Windows.",
                },
                Toggle("Skip cutscenes", "skip_cutscenes",
                    "Enter or Space skips movies and in-engine cutscenes. In online co-op only movies can be skipped, for both players."),
                Toggle("Skip unskippable ones", "skip_unskippable",
                    "Also allow skipping the cutscenes the original game does not let you skip.",
                    "NO", "YES"),
                Toggle("God mode (cheat)", "god_mode", "The player takes no damage. Single player only."),
            };

            // The launcher itself.
            var advanced = new List<Row>
            {
                Toggle("Enable logging", "enable_logging", "Write game logs to files."),
                Toggle("Co-op log", "coop_debug",
                    "Writes coop_debug.log in the game folder: the online co-op lobby, for investigating connection problems."),
                Toggle("Classic appearance", "classic_style", "Restore the previous launcher appearance.", "NO", "YES"),
                Toggle("Close the launcher", "close_on_launch", "Close this window once the game has started.", "NO", "YES"),
                new Row
                {
                    Kind = RowKind.Text, Label = "Extra arguments", Key = "extra_args", MaxLen = 1000,
                    Placeholder = () => "--flag=value ...",
                    Desc = "Extra command line arguments for the game, appended at the end (for advanced users)."
                },
                new Row
                {
                    Kind = RowKind.Button, Label = "Desktop shortcut", ButtonText = () => "CREATE",
                    Click = () =>
                    {
                        bool ok = Installer.CreateDesktopShortcut();
                        ShowToast(L.T(ok ? "Shortcut created on the desktop" : "Could not create the shortcut"), !ok);
                    },
                    Desc = "Create an \"Army of Two: The 40th Day\" shortcut on the desktop that starts this launcher."
                },
                new Row
                {
                    Kind = RowKind.Button, Label = "Launcher settings", ButtonText = () => "RESET",
                    Click = () =>
                    {
                        S.Reset();
                        S.Save();
                        LanguageChanged();
                        foreach (Row r in AllRows().Where(r => r.Box != null))
                        {
                            r.Box.Text = S[r.Key];
                        }
                        LayoutRows();
                        ShowToast(L.T("Settings reset to defaults"), false);
                    },
                    Desc = "Return every launcher setting to its default. Game files are not changed."
                },
            };

            tabs = new[] { graphics, game, controls, KeyboardRows(), PadRows(), SplitRows(), online, extras, advanced, AchievementRows() };

            foreach (Row r in AllRows().Where(r => r.Kind == RowKind.Text))
            {
                Row row = r;
                var tb = new TextBox
                {
                    BorderStyle = BorderStyle.None,
                    BackColor = TextBoxBack,
                    ForeColor = TextLight,
                    Font = new Font(famCond, 17f * scale, FontStyle.Regular, GraphicsUnit.Pixel),
                    MaxLength = row.MaxLen,
                    Text = S[row.Key],
                    Visible = false,
                };
                tb.TextChanged += (s, e) =>
                {
                    if (row.Allow != null)
                    {
                        // Typed or pasted: only the allowed characters stay.
                        string clean = new string(tb.Text.Where(row.Allow).ToArray());
                        if (clean != tb.Text)
                        {
                            int caret = Math.Max(0, tb.SelectionStart - (tb.Text.Length - clean.Length));
                            tb.Text = clean;
                            tb.SelectionStart = Math.Min(caret, clean.Length);
                            return;
                        }
                    }
                    S[row.Key] = tb.Text;
                };
                tb.Leave += (s, e) =>
                {
                    S.Save();
                    Invalidate();
                };
                tb.GotFocus += (s, e) =>
                {
                    int i = VisibleRows().IndexOf(row);
                    if (i >= 0)
                    {
                        sel = i;
                    }
                    Invalidate();
                };
                tb.HandleCreated += (s, e) => SetCueBanner(row);
                row.Box = tb;
                Controls.Add(tb);
            }
        }

        // The grey hint text of an empty text box.
        void SetCueBanner(Row row)
        {
            if (row.Placeholder != null && row.Box != null && row.Box.IsHandleCreated)
            {
                SendMessage(row.Box.Handle, 0x1501 /* EM_SETCUEBANNER */, (IntPtr)1, row.Placeholder());
            }
        }

        // The launcher's text follows the language setting at once.
        void LanguageChanged()
        {
            L.Set(S["language"]);
            foreach (Row r in AllRows().Where(r => r.Box != null))
            {
                SetCueBanner(r);
            }
            RefreshStats(); // the achievements' names are in the launcher's language
        }

        static string Shorten(string s, int n)
        {
            return s.Length <= n ? s : s.Substring(0, n - 1) + "…";
        }

        IEnumerable<Row> AllRows()
        {
            return tabs.SelectMany(t => t);
        }

        List<Row> VisibleRows()
        {
            return tabs[tab].Where(r => r.Visible()).ToList();
        }

        int FirstSelectable()
        {
            List<Row> rows = VisibleRows();
            for (int i = 0; i < rows.Count; i++)
            {
                if (rows[i].Selectable && rows[i].Enabled())
                {
                    return i;
                }
            }
            return 0;
        }

        Rectangle ToDevice(RectangleF r)
        {
            return Rectangle.Round(new RectangleF(r.X * scale, r.Y * scale, r.Width * scale, r.Height * scale));
        }

        // The real text box's left inside its field plate (after the red notch).
        const float TextBoxInset = 20;

        float ValueX
        {
            get { return ColX + ColW - 18 - ValueW; }
        }

        // Row positions for the current tab and the text boxes over them. A tab longer than the panel
        // scrolls; followSel keeps the current row in view.
        void LayoutRows(bool followSel = true)
        {
            List<Row> rows = VisibleRows();
            if (sel >= rows.Count || !rows[sel].Selectable)
            {
                sel = FirstSelectable();
            }
            float content = 0, selTop = 0, selH = 0;
            using (Graphics g = CreateGraphics())
            {
                g.ScaleTransform(scale, scale);
                for (int i = 0; i < rows.Count; i++)
                {
                    Row r = rows[i];
                    if (r.Kind == RowKind.Info)
                    {
                        SizeF sz = g.MeasureString(r.Text(), fSmall, (int)(ColW - 36 - (r.Count != null ? InfoCountW : 0)));
                        r.H = sz.Height + 16 + (r.Frac != null ? InfoBarH : 0);
                    }
                    else
                    {
                        r.H = RowH;
                    }
                    if (i == sel)
                    {
                        selTop = content;
                        selH = r.H;
                    }
                    content += r.H;
                }
            }
            // A last info row that does not fit is cut rather than scrolled to.
            if (rows.Count > 0 && rows[rows.Count - 1].Kind == RowKind.Info && content - rows[rows.Count - 1].H <= RowsView)
            {
                Row last = rows[rows.Count - 1];
                last.H = Math.Max(0, Math.Min(last.H, RowsView - (content - last.H)));
                content = Math.Min(content, RowsView);
            }
            // Scrolled by whole rows, so the top row is never cut.
            Func<float, float> rowsUp = v => (float)Math.Ceiling(v / RowH - 0.01) * RowH;
            maxScroll = Math.Max(0, rowsUp(content - RowsView));
            if (followSel && selH > 0)
            {
                if (selTop < scroll)
                {
                    scroll = selTop;
                }
                else if (selTop + selH > scroll + RowsView)
                {
                    scroll = rowsUp(selTop + selH - RowsView);
                }
            }
            scroll = Math.Max(0, Math.Min(maxScroll, scroll));
            float y = RowsTop - scroll;
            foreach (Row r in rows)
            {
                r.Y = y;
                y += r.H;
            }
            var visible = new HashSet<Row>(rows.Where(RowShown));
            foreach (Row r in AllRows().Where(r => r.Box != null))
            {
                // Real controls are drawn over everything: hidden under a question or an open list.
                bool show = screen == UiScreen.Settings && visible.Contains(r) && confirm == null && dropRow == null;
                if (!r.Box.Focused && r.Box.Text != S[r.Key])
                {
                    // Two pages show the player's name.
                    r.Box.Text = S[r.Key];
                }
                if (show)
                {
                    float boxH = 20;
                    r.Box.Bounds = ToDevice(new RectangleF(ValueX + TextBoxInset, r.Y + (RowH - boxH) / 2 + 1, ValueW - TextBoxInset - 12, boxH));
                    r.Box.Enabled = r.Enabled();
                }
                if (r.Box.Visible != show)
                {
                    if (!show && r.Box.Focused)
                    {
                        ActiveControl = null;
                    }
                    r.Box.Visible = show;
                }
            }
            Invalidate();
        }

        // ------------------------------------------------------------------
        // Actions

        void SetScreen(UiScreen s)
        {
            ActiveControl = null;
            FinishCapture(null);
            dropRow = null;
            scroll = 0;
            screen = s;
            hover = null;
            if (s == UiScreen.Settings)
            {
                // The achievements are a screen of their own on the same tabs: SETTINGS opens the last section,
                // not them (OpenAchievements switches to them after this).
                tab = settingsTab;
                sel = FirstSelectable();
            }
            else if (s == UiScreen.Install)
            {
                RefreshInstalled();
                instError = null;
                instSel = !gameOk && srcGame == null ? 1 : !updateOk && srcUpdate == null ? 2 : 3;
            }
            else
            {
                mainSel = 0;
            }
            LayoutRows();
        }

        void SetTab(int t)
        {
            if (t != AchievementsTab)
            {
                // LB / RB and Q / E go round the settings' sections; the achievements have their own screen.
                if (tab == AchievementsTab && t != tab)
                {
                    return;
                }
                t = (t + AchievementsTab) % AchievementsTab;
                settingsTab = t;
            }
            if (t == tab)
            {
                return;
            }
            ActiveControl = null;
            FinishCapture(null);
            dropRow = null;
            tab = t;
            sel = FirstSelectable();
            scroll = 0;
            LayoutRows();
        }

        void MoveSel(int dir)
        {
            List<Row> rows = VisibleRows();
            int i = sel;
            for (int n = 0; n < rows.Count; n++)
            {
                i = (i + dir + rows.Count) % rows.Count;
                if (rows[i].Selectable && rows[i].Enabled())
                {
                    sel = i;
                    break;
                }
            }
            ActiveControl = null;
            FinishCapture(null);
            LayoutRows();
        }

        void Change(Row r, int dir)
        {
            if (r == null || !r.Enabled())
            {
                return;
            }
            switch (r.Kind)
            {
                case RowKind.Choice:
                {
                    if (r.Drop && dir == 0)
                    {
                        OpenDrop(r);
                        return;
                    }
                    int i = Array.IndexOf(r.Values, S[r.Key]);
                    i = i < 0 ? 0 : (i + (dir == 0 ? 1 : dir) + r.Values.Length) % r.Values.Length;
                    if (!SetChoice(r, r.Values[i]))
                    {
                        return;
                    }
                    break;
                }
                case RowKind.Slider:
                {
                    if (dir == 0)
                    {
                        return;
                    }
                    SetSlider(r, S.Double(r.Key) + dir * r.Step);
                    break;
                }
                case RowKind.Button:
                    if (dir == 0)
                    {
                        r.Click();
                    }
                    return;
                case RowKind.Text:
                    if (dir == 0 && r.Box != null)
                    {
                        r.Box.Focus();
                        r.Box.SelectAll();
                    }
                    return;
                case RowKind.Achievement:
                    if (dir == 0)
                    {
                        ToggleHiddenDesc(r);
                    }
                    return;
                case RowKind.Bind:
                    if (capturing == r)
                    {
                        FinishCapture(null);
                        return;
                    }
                    if (dir == 0 || (!r.Pad && dir > 0))
                    {
                        StartCapture(r, dir > 0);
                        return;
                    }
                    if (!r.Pad)
                    {
                        return;
                    }
                    int k = Array.IndexOf(r.Values, S[r.Key]);
                    k = k < 0 ? 0 : (k + dir + r.Values.Length) % r.Values.Length;
                    S[r.Key] = r.Values[k];
                    break;
                default:
                    return;
            }
            S.Save();
            LayoutRows();
        }

        void SetSlider(Row r, double v)
        {
            v = Math.Round(v / r.Step) * r.Step;
            v = Math.Max(r.Min, Math.Min(r.Max, v));
            S[r.Key] = v.ToString("0.###", CultureInfo.InvariantCulture);
            Invalidate();
        }

        void ShowToast(string text, bool bad)
        {
            toast = text;
            toastBad = bad;
            toastUntil = DateTime.UtcNow.AddSeconds(bad ? 6 : 3.5);
            Invalidate();
        }

        bool BrowseGame()
        {
            using (var dlg = new OpenFileDialog())
            {
                dlg.Title = L.T("Where is ao40recomp.exe?");
                dlg.Filter = "Army of Two: The 40th Day (ao40recomp.exe)|ao40recomp.exe|" + L.T("Programs") + " (*.exe)|*.exe";
                if (gameExe != null)
                {
                    dlg.InitialDirectory = Path.GetDirectoryName(gameExe);
                }
                if (dlg.ShowDialog(this) != DialogResult.OK)
                {
                    return false;
                }
                gameExe = dlg.FileName;
                S["game_path"] = gameExe;
                S.Save();
                RefreshInstalled();
                Invalidate();
                return true;
            }
        }

        void Firewall()
        {
            if (gameExe == null)
            {
                ShowToast(L.T("Set the game path first"), true);
                return;
            }
            if (Game.AllowThroughFirewall(gameExe))
            {
                ShowToast(L.T("Done: incoming connections to the game are allowed"), false);
            }
            else
            {
                ShowToast(L.T("Failed (the administrator prompt has to be confirmed)"), true);
            }
        }

        // Play: look for a host on the network (off the UI thread), then start
        // the game as a partner if one answered, otherwise as the host.
        // The player name's state on the OpenPortroid server, under the name on the Network page.
        // From a background thread: redraw on the UI thread.
        void RedrawLater()
        {
            try
            {
                BeginInvoke((Action)Invalidate);
            }
            catch (InvalidOperationException)
            {
            }
        }

        string NickStateText()
        {
            string name = Nicks.Name(S);
            string st = Nicks.State(name, Nicks.Key(S), () =>
            {
                try
                {
                    BeginInvoke((Action)Invalidate);
                }
                catch (InvalidOperationException)
                {
                }
            });
            switch (st)
            {
                case "yours":
                    return L.F("The name {0} is yours.", name);
                case "free":
                    return L.F("The name {0} is free: it becomes yours when you press Play.", name);
                case "taken":
                    return L.F("The name {0} is taken by another player: choose another.", name);
                case "invalid":
                    return L.T("Only Latin letters, digits, _ and - (up to 15).");
                case "checking":
                    return L.F("Checking the name {0}…", name);
                default:
                    return L.T("The OpenPortroid server does not answer: the name could not be checked.");
            }
        }

        void Play()
        {
            if (searching)
            {
                return;
            }
            if (gameExe == null || !File.Exists(gameExe))
            {
                gameExe = Game.Find(S);
                if (gameExe == null && !BrowseGame())
                {
                    return;
                }
            }
            RefreshInstalled();
            if (!Installed)
            {
                SetScreen(UiScreen.Install);
                return;
            }
            if (Game.IsRunning())
            {
                ShowToast(L.T("The game is already running"), true);
                return;
            }
            string manual = S["host_ip"].Trim();
            if (S["net_mode"] == "openportroid")
            {
                // The OpenPortroid server: both games are its clients, nobody to look for. The name is claimed
                // first (a name another player owns would show as a guest's in the lobby).
                string name = Nicks.Name(S), key = Nicks.Key(S);
                searching = true;
                searchLabel = "CHECKING THE NAME…";
                Invalidate();
                var ct = new System.Threading.Thread(() =>
                {
                    string r = Nicks.Ask("claim", name, key);
                    try
                    {
                        BeginInvoke(new Action(() =>
                        {
                            Nicks.Recheck();
                            if (r == "taken" || r == "invalid")
                            {
                                searching = false;
                                ShowToast(r == "taken" ? L.F("The name {0} is taken: choose another in Settings → Network", name)
                                                       : L.T("Only Latin letters, digits, _ and - (up to 15)."), true);
                                Invalidate();
                                return;
                            }
                            // Claimed, or the server is not answering (the game tries it anyway).
                            StartGame(null);
                        }));
                    }
                    catch (InvalidOperationException)
                    {
                    }
                });
                ct.IsBackground = true;
                ct.Start();
                return;
            }
            if (S["net_mode"] != "lan" && S["net_mode"] != "steam")
            {
                StartGame(null);
                return;
            }
            searchLabel = "LOOKING FOR A HOST…";
            searching = true;
            Invalidate();
            var th = new System.Threading.Thread(() =>
            {
                string host = null;
                try
                {
                    host = Discovery.FindHost(manual, 1200);
                }
                catch
                {
                }
                try
                {
                    BeginInvoke(new Action(() => StartGame(host)));
                }
                catch (InvalidOperationException)
                {
                    // The form was closed meanwhile.
                }
            });
            th.IsBackground = true;
            th.Start();
        }

        void StartGame(string host)
        {
            if (IsDisposed || Disposing)
            {
                return;
            }
            searching = false;
            Game.ImportGameSettings(S, gameExe); // changed in the game since the launcher opened
            S["tab"] = settingsTab.ToString(CultureInfo.InvariantCulture);
            S.Save();
            try
            {
                Game.Start(gameExe, S, host);
            }
            catch (Exception ex)
            {
                ShowToast(L.F("Could not start the game: {0}", ex.Message), true);
                return;
            }
            ShowToast(host != null ? L.F("Host found: {0} - joining", host) : L.T("No host found - hosting a game"), false);
            if (S.Bool("close_on_launch"))
            {
                Close();
            }
        }

        // ------------------------------------------------------------------
        // Input

        void ActivateMain(int i)
        {
            if (i == 0)
            {
                Play();
            }
            else if (i == 1)
            {
                SetScreen(UiScreen.Settings);
            }
            else if (i == 3)
            {
                OpenAchievements();
            }
            else
            {
                Close();
            }
        }

        // The main menu's items top to bottom: PLAY, SETTINGS, ACHIEVEMENTS, EXIT (mainSel 0, 1, 3, 2).
        static readonly int[] MainOrder = { 0, 1, 3, 2 };

        void MainMove(int dir)
        {
            int i = Array.IndexOf(MainOrder, mainSel);
            mainSel = MainOrder[(i + dir + MainOrder.Length) % MainOrder.Length];
            Invalidate();
        }

        void UsePad(bool pad)
        {
            if (padInput != pad)
            {
                padInput = pad;
                Invalidate();
            }
        }

        void OnPad(int b)
        {
            UsePad(true);
            if (confirm != null)
            {
                ConfirmPad(b);
                return;
            }
            if (NotesShown)
            {
                switch (b)
                {
                    case Gamepad.DpadUp: ScrollNotes(-2); break;
                    case Gamepad.DpadDown: ScrollNotes(2); break;
                    case Gamepad.A:
                    case Gamepad.B:
                    case Gamepad.Start:
                        CloseNotes();
                        break;
                }
                return;
            }
            if (PromptShown)
            {
                switch (b)
                {
                    case Gamepad.DpadLeft:
                    case Gamepad.DpadRight:
                        promptSel = 1 - promptSel;
                        Invalidate();
                        break;
                    case Gamepad.A:
                    case Gamepad.Start:
                        PromptActivate();
                        break;
                    case Gamepad.B:
                        ClosePrompt();
                        break;
                }
                return;
            }
            if (capturing != null)
            {
                return; // OnPadRaw
            }
            if (screen == UiScreen.Settings && dropRow != null)
            {
                DropPad(b);
                return;
            }
            if (RevealFocus(b == Gamepad.A || b == Gamepad.Start))
            {
                return;
            }
            if (screen == UiScreen.Main)
            {
                switch (b)
                {
                    case Gamepad.DpadUp:
                    case Gamepad.DpadLeft:
                        MainMove(-1);
                        break;
                    case Gamepad.DpadDown:
                    case Gamepad.DpadRight:
                        MainMove(1);
                        break;
                    case Gamepad.A:
                    case Gamepad.Start:
                        ActivateMain(mainSel);
                        break;
                    case Gamepad.Y:
                        OpenVersions();
                        break;
                    case Gamepad.B:
                        Close();
                        break;
                }
                return;
            }
            if (screen == UiScreen.Install)
            {
                InstallPad(b);
                return;
            }
            Row cur = SelectedRow();
            switch (b)
            {
                case Gamepad.DpadUp: MoveSel(-1); break;
                case Gamepad.DpadDown: MoveSel(1); break;
                case Gamepad.DpadLeft: Change(cur, -1); break;
                case Gamepad.DpadRight: Change(cur, 1); break;
                case Gamepad.LB: SetTab(tab - 1); break;
                case Gamepad.RB: SetTab(tab + 1); break;
                case Gamepad.B: SetScreen(UiScreen.Main); break;
                case Gamepad.A: Change(cur, 0); break;
            }
        }

        Row SelectedRow()
        {
            List<Row> rows = VisibleRows();
            return sel >= 0 && sel < rows.Count ? rows[sel] : null;
        }

        protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
        {
            UsePad(false);
            if (confirm != null)
            {
                return ConfirmKey(keyData);
            }
            if (NotesShown)
            {
                return NotesKey(keyData);
            }
            if (PromptShown)
            {
                switch (keyData)
                {
                    case Keys.Left:
                    case Keys.Right:
                    case Keys.Tab:
                    case Keys.Shift | Keys.Tab:
                        promptSel = 1 - promptSel;
                        Invalidate();
                        return true;
                    case Keys.Enter:
                    case Keys.Space:
                        PromptActivate();
                        return true;
                    case Keys.Escape:
                        ClosePrompt();
                        return true;
                }
                return true;
            }
            if (screen == UiScreen.Settings && capturing != null)
            {
                return CaptureKey(ref msg, keyData);
            }
            if (screen == UiScreen.Settings && dropRow != null)
            {
                return DropKey(keyData);
            }
            if (!(ActiveControl is TextBox) && RevealFocus(keyData == Keys.Enter || keyData == Keys.Space))
            {
                return true;
            }
            if (screen == UiScreen.Main)
            {
                switch (keyData)
                {
                    case Keys.Up:
                    case Keys.Left:
                    case Keys.Shift | Keys.Tab:
                        MainMove(-1);
                        return true;
                    case Keys.Down:
                    case Keys.Right:
                    case Keys.Tab:
                        MainMove(1);
                        return true;
                    case Keys.Enter:
                    case Keys.Space:
                        ActivateMain(mainSel);
                        return true;
                    case Keys.Escape:
                        Close();
                        return true;
                }
                return base.ProcessCmdKey(ref msg, keyData);
            }
            if (screen == UiScreen.Install)
            {
                return InstallKey(keyData) || base.ProcessCmdKey(ref msg, keyData);
            }
            if (ActiveControl is TextBox)
            {
                // Everything not listed here (letters, Q/E, Space, Backspace...)
                // belongs to the text box.
                switch (keyData)
                {
                    case Keys.Up: MoveSel(-1); return true;
                    case Keys.Down: MoveSel(1); return true;
                    case Keys.Tab: MoveSel(1); return true;
                    case Keys.Shift | Keys.Tab: MoveSel(-1); return true;
                    case Keys.Escape:
                    case Keys.Enter:
                        ActiveControl = null;
                        Invalidate();
                        return true;
                }
                return base.ProcessCmdKey(ref msg, keyData);
            }
            Row cur = SelectedRow();
            switch (keyData)
            {
                case Keys.Up: MoveSel(-1); return true;
                case Keys.Down: MoveSel(1); return true;
                case Keys.Left: Change(cur, -1); return true;
                case Keys.Right: Change(cur, 1); return true;
                case Keys.Space:
                case Keys.Enter:
                    Change(cur, 0);
                    return true;
                case Keys.Delete:
                case Keys.Back:
                    if (cur != null && cur.Kind == RowKind.Bind && !cur.Pad && cur.Enabled())
                    {
                        ClearBind(cur);
                    }
                    return true;
                case Keys.Escape: SetScreen(UiScreen.Main); return true;
                case Keys.Tab:
                case Keys.PageDown:
                case Keys.E:
                    SetTab(tab + 1);
                    return true;
                case Keys.Shift | Keys.Tab:
                case Keys.PageUp:
                case Keys.Q:
                    SetTab(tab - 1);
                    return true;
            }
            return base.ProcessCmdKey(ref msg, keyData);
        }

        PointF Logical(Point p)
        {
            return new PointF(p.X / scale, p.Y / scale);
        }

        Hot HitTest(PointF p)
        {
            for (int i = hots.Count - 1; i >= 0; i--)
            {
                if (hots[i].R.Contains(p))
                {
                    return hots[i];
                }
            }
            return null;
        }

        // A hot region with a row index was entered/pressed.
        void SelectFromHot(Hot h)
        {
            if (h == null || h.Row < 0)
            {
                return;
            }
            if (screen == UiScreen.Main)
            {
                mainSel = h.Row;
            }
            else if (screen == UiScreen.Install)
            {
                instSel = h.Row;
            }
            else
            {
                sel = h.Row;
            }
        }

        protected override void OnMouseMove(MouseEventArgs e)
        {
            base.OnMouseMove(e);
            PointF p = Logical(e.Location);
            if (dragging != null)
            {
                dragging.Drag(p.X);
                return;
            }
            Hot h = HitTest(p);
            string old = hover == null ? null : hover.Id;
            hover = h;
            Cursor = h != null && (h.Click != null || h.Drag != null) ? Cursors.Hand : Cursors.Default;
            // Windows also sends mouse moves without a move (after a repaint, a window shown): only a
            // real move hands the highlight to the mouse, so keyboard focus is not lost to them.
            bool moved = e.Location != lastMouse;
            lastMouse = e.Location;
            if (moved && !(ActiveControl is TextBox))
            {
                // With the mouse, only the item under the pointer is lit: over an item it becomes the
                // current one, off the items nothing is lit.
                if (h != null && h.Row >= 0)
                {
                    int cur = screen == UiScreen.Main ? mainSel : screen == UiScreen.Install ? instSel : sel;
                    if (h.Row != cur || focusHidden)
                    {
                        SelectFromHot(h);
                        focusHidden = false;
                        Invalidate();
                    }
                }
                else if (!focusHidden)
                {
                    focusHidden = true;
                    Invalidate();
                }
            }
            if ((h == null ? null : h.Id) != old)
            {
                Invalidate();
            }
        }

        protected override void OnMouseLeave(EventArgs e)
        {
            base.OnMouseLeave(e);
            hover = null;
            // The pointer left the window (not just moved onto a text box): nothing stays lit, unless
            // a text box is being edited.
            if (!ClientRectangle.Contains(PointToClient(Cursor.Position)) && !(ActiveControl is TextBox))
            {
                focusHidden = true;
            }
            Invalidate();
        }

        // Whether item i of a list whose current item is cur is drawn lit.
        bool Lit(int cur, int i)
        {
            return !focusHidden && cur == i;
        }

        // With the highlight hidden, the first key or button shows it; an activation only shows it (so
        // nothing invisible is pressed), a move goes on from it.
        bool RevealFocus(bool activation)
        {
            if (!focusHidden)
            {
                return false;
            }
            focusHidden = false;
            Invalidate();
            return activation;
        }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            UsePad(false);
            if (screen == UiScreen.Settings && CaptureMouse(e.Button))
            {
                return;
            }
            if (e.Button != MouseButtons.Left)
            {
                return;
            }
            PointF p = Logical(e.Location);
            Hot h = HitTest(p);
            SelectFromHot(h);
            if (h != null && h.Row >= 0)
            {
                focusHidden = false;
            }
            if (h != null && h.Drag != null)
            {
                ActiveControl = null;
                dragging = h;
                h.Drag(p.X);
                return;
            }
            if (h != null && h.Click != null)
            {
                if (!(screen == UiScreen.Settings && SelectedRow() != null && SelectedRow().Kind == RowKind.Text && h.Row == sel))
                {
                    ActiveControl = null;
                }
                pressed = h.Id;
                h.Click();
                Invalidate();
                return;
            }
            ActiveControl = null;
            Invalidate();
            // Empty space drags the window.
            ReleaseCapture();
            SendMessage(Handle, 0xA1 /* WM_NCLBUTTONDOWN */, (IntPtr)2 /* HTCAPTION */, IntPtr.Zero);
        }

        protected override void OnMouseUp(MouseEventArgs e)
        {
            base.OnMouseUp(e);
            if (pressed != null)
            {
                pressed = null;
                Invalidate();
            }
            if (dragging != null)
            {
                dragging = null;
                S.Save();
                LayoutRows();
            }
        }

        [DllImport("user32.dll")]
        static extern bool ReleaseCapture();

        [DllImport("user32.dll")]
        static extern IntPtr SendMessage(IntPtr hWnd, int msg, IntPtr wParam, IntPtr lParam);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        static extern IntPtr SendMessage(IntPtr hWnd, int msg, IntPtr wParam, string lParam);

        // ------------------------------------------------------------------
        // Painting

        Hot AddHot(RectangleF r, string id, Action click, int row = -1)
        {
            var h = new Hot { R = r, Id = id, Click = click, Row = row };
            hots.Add(h);
            return h;
        }

        bool IsHover(string id)
        {
            return hover != null && hover.Id == id;
        }

        protected override void OnResize(EventArgs e)
        {
            base.OnResize(e);
            ApplyScale();
            // While an edge is dragged the old backdrops are stretched (built again on release).
            if (!liveSizing)
            {
                DropBackdrops();
            }
            Invalidate();
        }

        // Main screen: the art over the whole window; the controls start at ArtBottom.
        const float ArtBottom = 488;

        // Draws src into dest (device pixels) cropped to cover it, centred.
        static void DrawCover(Graphics g, Bitmap src, RectangleF dest)
        {
            float sa = (float)src.Width / src.Height, da = dest.Width / dest.Height;
            RectangleF s = sa > da
                ? new RectangleF((src.Width - src.Height * da) / 2, 0, src.Height * da, src.Height)
                : new RectangleF(0, (src.Height - src.Width / da) / 2, src.Width, src.Width / da);
            using (var ia = new ImageAttributes())
            {
                ia.SetWrapMode(WrapMode.TileFlipXY);
                g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                g.DrawImage(src, Rectangle.Round(dest), s.X, s.Y, s.Width, s.Height, GraphicsUnit.Pixel, ia);
            }
        }

        // Backdrops are built once per window size in the screen's pixel format (premultiplied alpha
        // blits fastest), with everything that never changes already on them.
        Bitmap NewBackdrop()
        {
            return new Bitmap(ClientSize.Width, ClientSize.Height, PixelFormat.Format32bppPArgb);
        }

        // The art over the whole window, shaded at the top and the bottom, and the logo,
        // so nothing of that is painted per frame.
        Bitmap MainBackdrop(Bitmap src)
        {
            Bitmap bmp = NewBackdrop();
            using (Graphics bg = Graphics.FromImage(bmp))
            {
                bg.Clear(InkDeep);
                DrawCover(bg, src, new RectangleF(0, 0, bmp.Width, bmp.Height));
                // Shade: a little at the top (the window's buttons), the bottom half for the menu and the links,
                // and the left for the menu.
                float top = 110 * scale, bottom = bmp.Height * 0.48f;
                using (var d = new LinearGradientBrush(new RectangleF(0, 0, bmp.Width, top + 1), Color.FromArgb(130, InkDeep), Color.FromArgb(0, InkDeep), LinearGradientMode.Vertical))
                {
                    bg.FillRectangle(d, 0, 0, bmp.Width, top);
                }
                using (var d = new LinearGradientBrush(new RectangleF(0, bmp.Height - bottom - 1, bmp.Width, bottom + 1), Color.FromArgb(0, InkDeep), Color.FromArgb(235, InkDeep), LinearGradientMode.Vertical))
                {
                    d.InterpolationColors = new ColorBlend
                    {
                        Colors = new[] { Color.FromArgb(0, InkDeep), Color.FromArgb(140, InkDeep), Color.FromArgb(235, InkDeep) },
                        Positions = new[] { 0f, 0.55f, 1f },
                    };
                    bg.FillRectangle(d, 0, bmp.Height - bottom, bmp.Width, bottom);
                }
                float leftW = bmp.Width * 0.42f;
                using (var d = new LinearGradientBrush(new RectangleF(0, 0, leftW + 1, bmp.Height), Color.FromArgb(150, InkDeep), Color.FromArgb(0, InkDeep), LinearGradientMode.Horizontal))
                {
                    bg.FillRectangle(d, 0, 0, leftW, bmp.Height);
                }
                InkSplatter(bg, bmp.Width, bmp.Height, 2024);
                DrawRecompilation(bg, bmp);
                bg.ScaleTransform(scale, scale);
                if (logo != null)
                {
                    float lw = LogoWidth, lh = lw * logo.Height / logo.Width;
                    float left = LogoAlign == "left" ? 40 : LogoAlign == "right" ? W - 40 - lw : (W - lw) / 2;
                    bg.InterpolationMode = InterpolationMode.HighQualityBicubic;
                    bg.DrawImage(logo, new RectangleF(left, ArtBottom - lh - LogoGap, lw, lh));
                }
            }
            return bmp;
        }

        static readonly RectangleF DockR = new RectangleF(24, ArtBottom, W - 48, 148);

        // Settings and install: the art blurred under a deep ink wash.
        Bitmap DimBackdrop(Bitmap src)
        {
            Bitmap bmp = NewBackdrop();
            using (Graphics bg = Graphics.FromImage(bmp))
            {
                DrawCover(bg, src, new RectangleF(0, 0, bmp.Width, bmp.Height));
                using (var wash = new SolidBrush(Color.FromArgb(176, InkDeep)))
                {
                    bg.FillRectangle(wash, 0, 0, bmp.Width, bmp.Height);
                }
                // Darker under the sections and the rows (as the game's options over the game), lighter to the right.
                float side = (AsideX - 20) * scale;
                using (var d = new LinearGradientBrush(new RectangleF(0, 0, side + 1, bmp.Height), Color.FromArgb(200, InkDeep), Color.FromArgb(40, InkDeep), LinearGradientMode.Horizontal))
                {
                    bg.FillRectangle(d, 0, 0, side, bmp.Height);
                }
                InkSplatter(bg, bmp.Width, bmp.Height, 1337);
            }
            return bmp;
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            hots.Clear();

            if (ClientSize.Width > 0)
            {
                if (bgMain == null && bgMainSrc != null)
                {
                    bgMain = MainBackdrop(bgMainSrc);
                }
                if (bgDim == null && bgDimSrc != null)
                {
                    bgDim = DimBackdrop(bgDimSrc);
                }
            }
            Bitmap bg = screen == UiScreen.Main ? bgMain : bgDim;
            g.CompositingMode = CompositingMode.SourceCopy;
            if (bg != null && bg.Size == ClientSize)
            {
                g.DrawImageUnscaled(bg, 0, 0);
            }
            else if (bg != null)
            {
                g.InterpolationMode = InterpolationMode.Bilinear;
                g.DrawImage(bg, new Rectangle(Point.Empty, ClientSize));
            }
            g.CompositingMode = CompositingMode.SourceOver;

            g.ScaleTransform(scale, scale);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.PixelOffsetMode = PixelOffsetMode.Half;
            g.TextRenderingHint = TextRenderingHint.AntiAliasGridFit;

            if (screen == UiScreen.Main)
            {
                DrawMain(g);
                if (PromptShown)
                {
                    hots.Clear();
                    DrawPrompt(g);
                }
                else if (NotesShown)
                {
                    hots.Clear();
                    DrawNotes(g);
                }
                DrawTitleBar(g, "Launcher", false, false);
            }
            else if (screen == UiScreen.Install)
            {
                DrawInstall(g);
                DrawTitleBar(g, "Installation", false, false);
            }
            else
            {
                DrawSettings(g);
                DrawTitleBar(g, "Settings", true, true);
            }
            if (confirm != null)
            {
                hots.Clear();
                DrawConfirm(g);
            }
            DrawToast(g);
            DrawFrame(g);
        }

        static StringFormat CenterFmt()
        {
            return new StringFormat
            {
                Alignment = StringAlignment.Center,
                LineAlignment = StringAlignment.Center,
                Trimming = StringTrimming.EllipsisCharacter,
                FormatFlags = StringFormatFlags.NoWrap,
            };
        }

        string Summary()
        {
            double scale = Math.Max(1.0, Math.Min(4.0, S.Double("render_scale")));
            string mode = S.Bool("fullscreen") ? L.T("Fullscreen") : L.F("Window {0}", S["window_size"].Replace("x", "×"));
            string aspect = S["aspect_ratio"] == "auto" ? "" : " " + S["aspect_ratio"];
            return string.Format("{0}×{1}{2}  ·  {3}  ·  {4} FPS", (int)Math.Round(1280 * scale), (int)Math.Round(720 * scale),
                aspect, mode, S.Int("fps"));
        }

        void DrawMain(Graphics g)
        {
            bool install = gameExe != null && !Installed;

            // Bottom left, as the game's main menu: PLAY large, then SETTINGS, ACHIEVEMENTS (with the count), EXIT;
            // the lit item on the red slanted bar.
            const float mx = 46;
            string playText = L.T(searching ? searchLabel : install ? "INSTALL" : "PLAY");
            var items = new[]
            {
                new { Id = "play", Sel = 0, Text = playText, Font = searching ? fInstall : fPlay, H = 62f, Side = "" },
                new { Id = "settings", Sel = 1, Text = L.T("SETTINGS"), Font = fMenu, H = 36f, Side = "" },
                new { Id = "achievements", Sel = 3, Text = L.T("ACHIEVEMENTS"), Font = fMenu, H = 36f, Side = achTotal > 0 ? achGot + " / " + achTotal : "" },
                new { Id = "exit", Sel = 2, Text = L.T("EXIT"), Font = fMenu, H = 36f, Side = "" },
            };
            if (!ClassicStyle)
            {
                using (var path = new GraphicsPath())
                {
                    path.AddEllipse(-240, 335, 710, 300);
                    using (var shade = new PathGradientBrush(path))
                    {
                        shade.CenterColor = Color.FromArgb(140, InkDeep);
                        shade.SurroundColors = new[] { Color.Transparent };
                        g.FillPath(shade, path);
                    }
                }
            }
            float y = 382;
            foreach (var it in items)
            {
                bool lit = it.Sel == 0 ? !searching && (Lit(mainSel, 0) || IsHover(it.Id)) : Lit(mainSel, it.Sel) || IsHover(it.Id);
                float w = it.Sel == 0 ? 330 : 300;
                float shift = lit ? 8 : 0;
                var bar = new RectangleF(mx + shift, y + 3, w, it.H - 6);
                if (lit)
                {
                    HighlightBar(g, bar, true);
                }
                Color tc = lit ? Color.White : searching && it.Sel == 0 ? TextDim : Color.FromArgb(205, Paper);
                Caps(g, it.Text, it.Font, tc, new RectangleF(bar.X + 34, y, w - 40, it.H), it.Sel == 0 ? 2.4f : 1.6f, StringAlignment.Near);
                if (it.Side.Length > 0)
                {
                    // The count right after the item, on a small slanted tag (dark; white on the lit bar).
                    float tx = bar.X + 34 + CapsWidth(g, it.Text, it.Font, 1.6f) + 12;
                    float sw = CapsWidth(g, it.Side, fSection, 1.2f) + 18;
                    var tag = new RectangleF(tx, y + it.H / 2 - 10, sw, 20);
                    FillSkew(g, lit ? Color.FromArgb(240, 255, 255, 255) : Color.FromArgb(170, 0, 0, 0), tag);
                    Caps(g, it.Side, fSection, lit ? BloodInk : Ember, tag, 1.2f);
                }
                string id = it.Id;
                int selIndex = it.Sel;
                AddHot(new RectangleF(mx, y, w + 10, it.H), id, () => ActivateMain(selIndex), selIndex);
                y += it.H + (it.Sel == 0 ? 6 : 2);
            }
            if (gameExe == null)
            {
                var help = new RectangleF(mx + 34, y + 6, 520, 22);
                bool hv = IsHover("path");
                DrawText(g, L.T("Game not found — click to locate ao40recomp.exe"), fDesc, hv ? PaperHi : Crimson, help,
                    new StringFormat { LineAlignment = StringAlignment.Center, FormatFlags = StringFormatFlags.NoWrap });
                AddHot(help, "path", () => BrowseGame());
            }

            // Top left: the version, always, on the red label; a newer one adds a dark tab. A click (Y on the
            // gamepad) opens the version list.
            DrawVersionTag(g);

            // Bottom right: the project's links on red plates; before them, the gamepad's hints while it is in use.
            const float linkCy = 612;
            float px = LinkPlate(g, W - 40, linkCy, GitHubMarkPath, 16, Updates.ProjectPage, "GITHUB", L.T("SOURCE CODE"));
            px = LinkPlate(g, px - 12, linkCy, DiscordMarkPath, 24, DiscordInvite, "DISCORD", L.T("COMMUNITY"));
            if (padInput)
            {
                PadHints(g, px - 30, linkCy, new[] { new[] { "A" }, new[] { "Y" }, new[] { "B" } },
                    new[] { L.T("Select"), L.T("Version"), L.T("Exit") }, null);
            }
        }

        // The version label (top left of the main screen): "VERSION 1.5.0" on the red stamp, "▲ 1.6.0" on a dark
        // tab after it when the game's branch has a newer build.
        void DrawVersionTag(Graphics g)
        {
            Updates.Installed inst = Updates.InstalledGame();
            string ver = inst != null ? inst.Version : Updates.Current;
            string text = L.F("VERSION {0}", ver);
            const float x = 40, y = 30;
            bool hv = IsHover("version");
            SizeF sz = Stamp(g, text, fTag, x, y + (hv ? -2 : 0), -3f, 10, 6, 1.4f);
            var hot = new RectangleF(x - 4, y - 8, sz.Width + 8, sz.Height + 14);
            if (UpdateAvailable)
            {
                string nv = "▲ " + gameNew.Version;
                float tw = CapsWidth(g, nv, fSection, 1.2f) + 16;
                GraphicsState st = g.Save();
                g.TranslateTransform(x, y + (hv ? -2 : 0));
                g.RotateTransform(-3f);
                var tab = new RectangleF(sz.Width + 6, 4, tw, sz.Height - 8);
                Fill(g, BloodInk, tab);
                Caps(g, nv, fSection, Ember, tab, 1.2f);
                g.Restore(st);
                hot.Width += tw + 6;
            }
            AddHot(hot, "version", OpenVersions);
        }

        // The version list: the settings' VERSION AND FILES section on the game's version row, its list open (once
        // versions.json is read); before that, the release notes.
        void OpenVersions()
        {
            if (VersionRowsShown && pickRow != null)
            {
                SetScreen(UiScreen.Settings);
                SetTab(Array.IndexOf(tabNames, "VERSION AND FILES"));
                int i = VisibleRows().IndexOf(pickRow);
                if (i >= 0)
                {
                    sel = i;
                    LayoutRows();
                    OpenDrop(pickRow);
                }
                return;
            }
            if (UpdateAvailable)
            {
                OpenGamePrompt(gameNew);
            }
            else
            {
                LoadNotes(false);
            }
        }

        // A link as a slanted dog tag: the site's mark in white on a red block, its name and what it is beside it on
        // the dark; under the mouse the whole tag goes red and lifts. Ends at `right`; returns its left.
        float LinkPlate(Graphics g, float right, float cy, string svg, float box, string url, string name, string sub)
        {
            string id = "link " + url;
            bool hv = IsHover(id);
            const float h = 44, iconW = 50, padL = 12, padR = 22;
            float tw = Math.Max(CapsWidth(g, name, fTag, 2.2f), CapsWidth(g, sub, fBack, 1.4f));
            var r = new RectangleF(right - (iconW + padL + tw + padR), cy - h / 2, iconW + padL + tw + padR, h);
            if (hv)
            {
                r.Offset(0, -2);
            }
            float d = h * Slant;
            FillSkew(g, Color.FromArgb(150, 0, 0, 0), new RectangleF(r.X + 3, r.Y + 4, r.Width, r.Height));
            if (hv)
            {
                FillBrush(g, r, false, true);
            }
            else
            {
                FillSkew(g, Color.FromArgb(215, InkDeep), r);
                using (GraphicsPath p = SkewPath(r))
                using (var pen = new Pen(Color.FromArgb(60, Paper), 1f))
                {
                    g.DrawPath(pen, p);
                }
            }
            // The mark's block: the tag's left end.
            var block = new RectangleF(r.X, r.Y, iconW + d, r.Height);
            FillSkew(g, hv ? Color.FromArgb(120, 6, 6) : ClassicStyle ? Blood : Color.FromArgb(59, 50, 46), block);
            const float icon = 21;
            GraphicsState state = g.Save();
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TranslateTransform(block.X + (block.Width - icon) / 2, r.Y + (r.Height - icon) / 2);
            g.ScaleTransform(icon / box, icon / box);
            using (var b = new SolidBrush(Color.White))
            {
                g.FillPath(b, Mark(svg));
            }
            g.Restore(state);
            float tx = block.Right + padL - d / 2;
            Caps(g, name, fTag, hv ? Color.White : PaperHi, new RectangleF(tx, r.Y + 7, tw, 16), 2.2f, StringAlignment.Near);
            Caps(g, sub, fBack, hv ? Color.FromArgb(255, 220, 210) : TextDim, new RectangleF(tx - 3, r.Y + 25, tw, 12), 1.4f, StringAlignment.Near);
            AddHot(r, id, () =>
            {
                try
                {
                    System.Diagnostics.Process.Start(url);
                }
                catch (Exception e)
                {
                    ShowToast(e.Message, true);
                }
            });
            return r.X;
        }

        // The network mode, bottom right over the art, above the Discord / GitHub links: two segments, the
        // current one in paper, a small caption above; the segment under the mouse explains itself in a box
        // above the caption.
        static readonly string[] NetModes = { "openportroid", "steam" };
        static readonly string[] NetNames = { "OPENPORTROID", "STEAM" };
        static readonly string[] NetHints =
        {
            "Play with anyone on the internet through the OpenPortroid server (openportroid.com). No VPN, no open ports: " +
            "the server connects the two games directly or passes the game through itself.",
            "Play through Steam with Steam friends and anyone in this game's Steam lobbies: no VPN, no open ports. Steam must be running. On the local network the host is found automatically.",
        };
        const string SteamLockedHint = "Steam is not available yet: it comes in a later version. Until then play online through OpenPortroid.";

        // A mode that cannot be chosen yet (Game.SteamAvailable): drawn dim with a padlock, not clickable.
        static bool NetLocked(int i)
        {
            return NetModes[i] == "steam" && !Game.SteamAvailable;
        }

        // A small padlock, its left edge at x, centred on cy.
        static void DrawLock(Graphics g, float x, float cy, Color c)
        {
            var old = g.SmoothingMode;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            using (var pen = new Pen(c, 1.6f))
            using (var b = new SolidBrush(c))
            {
                g.DrawArc(pen, x + 1.8f, cy - 6.5f, 6.4f, 7f, 180, 180);
                g.DrawLine(pen, x + 1.8f, cy - 3f, x + 1.8f, cy - 0.5f);
                g.DrawLine(pen, x + 8.2f, cy - 3f, x + 8.2f, cy - 0.5f);
                g.FillRectangle(b, x, cy - 0.5f, 10, 7);
            }
            g.SmoothingMode = old;
        }

        void DrawNetPicker(Graphics g, float right, float bottom)
        {
            // Compact: each segment as wide as its name, small capitals.
            const float segH = 28, pad = 14, dotW = 12, sp = 1.6f;
            float top = bottom - 4 - segH; // the frame is 4 wider than the segments
            Font font = fBack;
            if (!snapshotting)
            {
                ServerStatus.Start(() =>
                {
                    try
                    {
                        BeginInvoke((Action)Invalidate);
                    }
                    catch (InvalidOperationException)
                    {
                    }
                });
            }
            var segW = new float[NetModes.Length];
            float total = 0;
            for (int i = 0; i < NetModes.Length; i++)
            {
                segW[i] = CapsWidth(g, NetNames[i], font, sp) + pad * 2 + (i == 0 ? dotW : NetLocked(i) ? dotW + 2 : 0);
                total += segW[i];
            }
            float x0 = right - 4 - total;
            var all = new RectangleF(x0, top, total, segH);
            var frame = RectangleF.Inflate(all, 4, 4);
            // What the picker is for, a small label above it (the art behind is light), on the same right edge.
            string cap = L.T("NETWORK FOR CO-OP AND ONLINE PLAY");
            float cw = CapsWidth(g, cap, fSmall, 0) + 24;
            var capR = new RectangleF(frame.Right - cw, frame.Y - 30, cw, 24);
            FillRound(g, Color.FromArgb(200, InkDeep), capR, 12);
            Caps(g, cap, fSmall, Color.FromArgb(214, 202, 192), capR, 0);
            FillRound(g, Color.FromArgb(200, InkDeep), frame, frame.Height / 2);
            string cur = S["net_mode"];
            int hovered = -1;
            float sx0 = x0;
            for (int i = 0; i < NetModes.Length; i++)
            {
                var r = new RectangleF(sx0, top, segW[i], segH);
                sx0 += segW[i];
                string id = "net_" + NetModes[i];
                bool locked = NetLocked(i);
                bool on = !locked && (cur == NetModes[i] || (i == 0 && (cur != "steam" || !Game.SteamAvailable)));
                bool hv = IsHover(id);
                if (hv)
                {
                    hovered = i;
                }
                bool down = pressed == id && hv && !locked;
                if (on)
                {
                    FillRound(g, down ? Paper : PaperHi, r, r.Height / 2);
                }
                else if (hv && !locked)
                {
                    FillRound(g, Color.FromArgb(down ? 50 : 30, 255, 255, 255), r, r.Height / 2);
                }
                Color tc = on ? InkDeep : locked ? Color.FromArgb(hv ? 150 : 110, 190, 182, 176) : hv ? PaperHi : Color.FromArgb(200, 190, 182);
                if (i == 0)
                {
                    // The server's state: a dot before the name.
                    float dx = r.X + pad, cy = r.Y + r.Height / 2;
                    using (var b = new SolidBrush(ServerStatus.DotColor))
                    {
                        g.FillEllipse(b, dx, cy - 3.5f, 7, 7);
                    }
                    if (on)
                    {
                        using (var p = new Pen(Color.FromArgb(120, InkDeep), 1f))
                        {
                            g.DrawEllipse(p, dx, cy - 3.5f, 7, 7);
                        }
                    }
                    Caps(g, NetNames[i], font, tc, new RectangleF(dx + dotW, r.Y, r.Width - pad - dotW, r.Height), sp, StringAlignment.Near);
                }
                else if (locked)
                {
                    float lx = r.X + pad;
                    DrawLock(g, lx, r.Y + r.Height / 2, tc);
                    Caps(g, NetNames[i], font, tc, new RectangleF(lx + dotW + 2, r.Y, r.Width - pad - dotW - 2, r.Height), sp, StringAlignment.Near);
                }
                else
                {
                    Caps(g, NetNames[i], font, tc, r, sp);
                }
                string mode = NetModes[i];
                AddHot(r, id, () =>
                {
                    if (locked)
                    {
                        return; // the hint above says why
                    }
                    S["net_mode"] = mode;
                    S.Save();
                    Invalidate();
                });
            }

            if (hovered >= 0)
            {
                string text = L.T(NetLocked(hovered) ? SteamLockedHint : NetHints[hovered]);
                const float tw = 440;
                var fmt = new StringFormat { Alignment = StringAlignment.Center };
                SizeF sz = g.MeasureString(text, fDesc, (int)(tw - 28), fmt);
                // OpenPortroid: the server's state under the text, with its dot.
                string st = hovered == 0 ? L.T(ServerStatus.Text) + " · " + ServerStatus.Host : null;
                float extra = st == null ? 0 : 24;
                float bh = sz.Height + 24 + extra;
                var box = new RectangleF(frame.Right - tw, capR.Y - 8 - bh, tw, bh);
                FillRound(g, Color.FromArgb(240, InkDeep), box, 12);
                OutlineRound(g, Hairline, box, 12);
                DrawText(g, text, fDesc, TextLight, new RectangleF(box.X + 14, box.Y + 12, tw - 28, sz.Height + 2), fmt);
                if (st != null)
                {
                    float sw = g.MeasureString(st, fDesc).Width;
                    float sy = box.Y + 10 + sz.Height + 12;
                    float sx = box.X + (tw - sw - 14) / 2;
                    using (var b = new SolidBrush(ServerStatus.DotColor))
                    {
                        g.FillEllipse(b, sx, sy - 4, 8, 8);
                    }
                    DrawText(g, st, fDesc, ServerStatus.DotColor, new RectangleF(sx + 14, sy - 10, sw + 4, 20),
                        new StringFormat { LineAlignment = StringAlignment.Center });
                }
            }
        }

        // The update window: over the art, the rest of the main screen dimmed and not clickable.
        void DrawPrompt(Graphics g)
        {
            Fill(g, Color.FromArgb(170, InkDeep), new RectangleF(0, 0, W, H));
            var box = new RectangleF((W - 520) / 2, 196, 520, 210);
            Panel(g, box, true);
            var text = new StringFormat { Alignment = StringAlignment.Center };
            var line1 = new RectangleF(box.X + 30, box.Y + 62, box.Width - 60, 42);
            var line2 = new RectangleF(box.X + 30, box.Y + 98, box.Width - 60, 36);
            Updates.Installed inst = updLauncher ? null : Updates.InstalledGame();
            Manifest.Branch br = updLauncher || manifest == null ? null : manifest.Find(gameTarget.Branch);
            string ver = updLauncher ? "v" + manifest.Launcher.Version
                : "v" + gameTarget.Version + (br != null ? " · " + L.T(br.Name) : "");

            if (updState == UpdState.Downloading || updState == UpdState.Installing)
            {
                Caps(g, L.F(updLauncher ? "UPDATING THE LAUNCHER TO {0}" : "UPDATING TO {0}", ver), fTitle, PaperHi,
                    new RectangleF(box.X, box.Y + 22, box.Width, 22), 2.4f);
                bool dl = updState == UpdState.Downloading;
                float t;
                string status;
                if (dl)
                {
                    long total = System.Threading.Interlocked.Read(ref updTotal), done = System.Threading.Interlocked.Read(ref updDone);
                    t = total > 0 ? (float)done / total : 0;
                    status = total > 0
                        ? L.F("Downloading: {0:0.0} of {1:0.0} MB", done / 1048576.0, total / 1048576.0)
                        : L.F("Downloading: {0:0.0} MB", done / 1048576.0);
                }
                else
                {
                    t = (float)updProgress;
                    status = L.F("Installing: {0:0}%", updProgress * 100);
                }
                DrawText(g, status, fLabel, TextLight, line1, text);
                Progress(g, new RectangleF(box.X + 40, box.Y + 104, box.Width - 80, 4), t);
                DrawText(g, L.T(updLauncher ? "The launcher restarts by itself when the update is installed." : "Do not close the launcher."),
                    fSmall, TextDim, new RectangleF(box.X + 30, box.Y + 118, box.Width - 60, 22), text);
                if (dl)
                {
                    var cancel = new RectangleF(box.X + (box.Width - 180) / 2, box.Bottom - 60, 180, 38);
                    FlatButton(g, cancel, L.T(cancelUpdate ? "CANCELLING…" : "CANCEL"), fBtn, false, !cancelUpdate, cancelUpdate);
                    AddHot(cancel, "upd_cancel", ClosePrompt);
                }
                return;
            }

            bool failed = updState == UpdState.Failed;
            bool noGame = !updLauncher && gameExe == null;
            Caps(g, L.T(failed ? "UPDATE FAILED" : noGame ? "DOWNLOAD THE GAME" : "UPDATE AVAILABLE"), fTitle, failed ? Crimson : PaperHi,
                new RectangleF(box.X, box.Y + 22, box.Width, 22), 2.4f);
            if (failed)
            {
                DrawText(g, updError, fLabel, TextLight, line1, text);
                DrawText(g, L.T(updLauncher ? "Try again, or go on with this launcher for now: it updates on the next start."
                    : "Try again, or download the archive from GitHub and extract it over this folder."), fSmall, TextDim, line2, text);
            }
            else
            {
                string have = inst == null ? null : "v" + inst.Version;
                DrawText(g, noGame ? L.F("The game program is not downloaded yet. Download {0}?", ver)
                    : have == null ? L.F("Version {0} is out. Update now?", ver)
                    : L.F("Version {0} is out, you have {1}. Update now?", ver, have), fLabel, TextLight, line1, text);
                DrawText(g, L.T(noGame ? "The launcher downloads and installs it by itself."
                    : "Settings and saves are kept. After LATER the launcher stops asking; the ! by the version stays until you update."),
                    fSmall, TextDim, line2, text);
            }

            var go = new RectangleF(box.X + box.Width / 2 - 10 - 180, box.Bottom - 66, 180, 42);
            var later = new RectangleF(box.X + box.Width / 2 + 10, box.Bottom - 66, 180, 42);
            bool onButton = IsHover("upd_go") || IsHover("upd_later");
            FlatButton(g, go, L.T(failed ? "RETRY" : noGame ? "DOWNLOAD" : "UPDATE"), fBtn, true, IsHover("upd_go") || (!onButton && promptSel == 0), false);
            FlatButton(g, later, L.T("LATER"), fBtn, false, IsHover("upd_later") || (!onButton && promptSel == 1), false);
            AddHot(go, "upd_go", StartUpdate);
            AddHot(later, "upd_later", ClosePrompt);
        }

        void DrawSettings(Graphics g)
        {
            // Top left: the section's name on the red stamp, what the screen is under it.
            bool achievements = tab == AchievementsTab;
            // A long name gets a smaller face, so the stamp stays over the sections' column.
            Font sf = fHead;
            string title = L.T(tabNames[tab]);
            if (CapsWidth(g, title, fHead, 1.6f) > SideW + 10)
            {
                sf = CapsWidth(g, title, fHeadMid, 1.4f) > SideW + 10 ? fHeadSmall : fHeadMid;
            }
            SizeF stamp = Stamp(g, title, sf, SideX, 40 + (fHead.Size - sf.Size) * 0.5f, -4f, 14, 7, 1.6f);
            string sub = achievements ? (achTotal > 0 ? L.F("{0} OF {1} UNLOCKED", achGot, achTotal) : "") : L.T("LAUNCHER SETTINGS");
            Caps(g, sub, fSection, TextDim, new RectangleF(SideX + 2, 40 + stamp.Height + 8, 400, 16), 3f, StringAlignment.Near);

            // Under it the sections, as the game's options list: slanted, the current one on the red bar with a
            // white dot; hairlines between the groups. The achievements are not in it (the main menu's item).
            float ty = 132;
            for (int i = 0; i < AchievementsTab && !achievements; i++)
            {
                var r = new RectangleF(SideX, ty, SideW, 32);
                bool on = i == tab;
                bool hv = IsHover("tab" + i);
                var bar = new RectangleF(r.X + (on ? 6 : 0), r.Y + 2, r.Width, r.Height - 4);
                if (on && !ClassicStyle)
                {
                    FillSkew(g, Blood, new RectangleF(bar.X + 8, r.Y + 10, 11, 12));
                }
                else if (on)
                {
                    HighlightBar(g, bar, true);
                    using (var white = new SolidBrush(Color.White))
                    {
                        g.FillEllipse(white, bar.X + 14, r.Y + r.Height / 2 - 3, 6, 6);
                    }
                }
                Color tc = on ? Color.White : hv ? PaperHi : TextDim;
                Caps(g, L.T(tabNames[i]), fNav, tc, new RectangleF(bar.X + 28, r.Y, r.Width - 30, r.Height), 1.2f, StringAlignment.Near);
                int t = i;
                AddHot(r, "tab" + i, () => SetTab(t));
                ty += 34;
                if (Array.IndexOf(TabBreaks, i) >= 0)
                {
                    Line(g, Color.FromArgb(40, 255, 255, 255), SideX + 26, ty + 4, SideX + SideW - 20, ty + 4);
                    ty += 10;
                }
            }

            List<Row> rows = VisibleRows();
            for (int i = 0; i < rows.Count; i++)
            {
                if (RowShown(rows[i]) && rows[i].H > 0)
                {
                    DrawRow(g, rows[i], i);
                }
            }
            DrawScrollBar(g);

            // Right: what the current row does. A setting's on a taped note; an achievement's (its icon, the date,
            // a link) stays on the dark, as before.
            var aside = new RectangleF(AsideX, 92, AsideW, PanelBottom - 92 - 40);
            Row cur = SelectedRow();
            // An achievement's stays when the mouse leaves the rows: its description can be clicked.
            if (cur != null && (!focusHidden || cur.Kind == RowKind.Achievement))
            {
                if (cur.Kind == RowKind.Achievement)
                {
                    var tf = new StringFormat();
                    SizeF ts = g.MeasureString(cur.Caption.ToUpper(), fNoteTitle, (int)(aside.Width - 20), tf);
                    DrawText(g, cur.Caption.ToUpper(), fNoteTitle, PaperHi, new RectangleF(aside.X + 10, aside.Y, aside.Width - 20, ts.Height + 2), tf);
                    float dy = aside.Y + ts.Height + 8;
                    DrawAchievementDesc(g, cur, new RectangleF(aside.X + 10, dy, aside.Width - 20, aside.Bottom - dy - 12));
                }
                else if (cur.Desc != null)
                {
                    Note(g, aside, ClassicStyle ? cur.Caption : null, L.T(cur.Desc), RowMeta(cur), aside.Height);
                }
            }
            DrawHints(g);
            DrawDrop(g);
        }

        // The note's last line: a setting's default value (as the game's options show "standard").
        string RowMeta(Row r)
        {
            string def;
            if (r.Key == null || !Settings.Defaults.TryGetValue(r.Key, out def))
            {
                return null;
            }
            if (r.Kind == RowKind.Choice)
            {
                int i = Array.IndexOf(r.Values, def);
                return i < 0 ? null : L.F("Default: {0}", r.ChoiceName(i));
            }
            if (r.Kind == RowKind.Slider)
            {
                double v;
                return double.TryParse(def, NumberStyles.Float, CultureInfo.InvariantCulture, out v) ? L.F("Default: {0}", r.Format(v)) : null;
            }
            return null;
        }

        static bool IsSwitch(Row r)
        {
            return r.Values != null && r.Values.Length == 2 && r.Values[0] == "0" && r.Values[1] == "1" &&
                   r.Names != null && r.Names[0] == "OFF" && r.Names[1] == "ON";
        }

        void DrawRow(Graphics g, Row r, int index)
        {
            var rr = new RectangleF(ColX, r.Y, ColW, r.H);
            if (r.Kind == RowKind.Info)
            {
                float countW = r.Count != null ? InfoCountW : 0;
                DrawText(g, r.Text(), fSmall, TextDim, new RectangleF(ColX + 16, r.Y + 8, ColW - 32 - countW, r.H - 8), StringFormat.GenericDefault);
                if (r.Count != null)
                {
                    var cfmt = new StringFormat { Alignment = StringAlignment.Far, FormatFlags = StringFormatFlags.NoWrap };
                    DrawText(g, r.Count(), fSmall, TextLight, new RectangleF(ColX + ColW - 16 - countW, r.Y + 8, countW, r.H - 8), cfmt);
                }
                if (r.Frac != null)
                {
                    float f = Math.Max(0, Math.Min(1, r.Frac()));
                    var bar = new RectangleF(ColX + 16, r.Y + r.H - InfoBarH, ColW - 32, 10);
                    Meter(g, bar, f, f >= 1 ? Ember : Paper, Color.FromArgb(60, 255, 255, 255));
                }
                return;
            }
            bool enabled = r.Enabled();
            bool selected = Lit(sel, index) || (r.Box != null && r.Box.Focused);
            if (selected)
            {
                SelectionBar(g, new RectangleF(rr.X, rr.Y + 2, rr.Width, rr.Height - 4));
                RowArrow(g, rr.X + 4, rr.Y + rr.Height / 2);
            }
            if (r.Kind == RowKind.Achievement)
            {
                DrawAchievementRow(g, r, rr, selected, "row" + tab + "_" + index, index);
                return;
            }
            Color labelColor = !enabled ? TextOff : selected ? Color.White : TextLight;
            var lfmt = new StringFormat { LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter, FormatFlags = StringFormatFlags.NoWrap };
            DrawText(g, r.Caption, fLabel, labelColor, new RectangleF(ColX + 22, r.Y, ValueX - ColX - 26, r.H), lfmt);

            float vx = ValueX;
            var vr = new RectangleF(vx, r.Y, ValueW, r.H);
            string id = "row" + tab + "_" + index;
            Color valColor = !enabled ? TextOff : selected ? Color.White : Color.FromArgb(226, 218, 212);

            switch (r.Kind)
            {
                case RowKind.Choice:
                {
                    if (r.Key == "enable_logging")
                    {
                        var check = new RectangleF(vr.X + (vr.Width - 16) / 2, vr.Y + (vr.Height - 16) / 2, 16, 16);
                        using (var pen = new Pen(valColor, 1.5f))
                        {
                            g.DrawRectangle(pen, check.X, check.Y, check.Width, check.Height);
                            if (S.Bool(r.Key))
                                g.DrawLines(pen, new[] { new PointF(check.X + 3, check.Y + 8), new PointF(check.X + 7, check.Y + 12), new PointF(check.X + 13, check.Y + 4) });
                        }
                        AddHot(rr, id, () => Change(r, 1), index);
                        break;
                    }
                    int i = Array.IndexOf(r.Values, S[r.Key]);
                    string text = Sentence(i >= 0 ? r.ChoiceName(i) : S[r.Key]);
                    // As the game's options: "◂ VALUE ▸" in capitals (on / off too); a list's ▾ instead of ▸.
                    AddHot(rr, id, () => Change(r, r.Drop ? 0 : 1), index);
                    var tr = new RectangleF(vx + 18, r.Y, ValueW - 36, r.H);
                    if (!ClassicStyle)
                    {
                        DrawText(g, text, fReading, valColor, tr, CenterFmt());
                    }
                    else if (CapsWidth(g, text, fValue, 1.2f) > tr.Width)
                    {
                        DrawText(g, text.ToUpper(), fValue, valColor, tr, CenterFmt());
                    }
                    else
                    {
                        Caps(g, text, fValue, valColor, tr, 1.2f);
                    }
                    Color dim = selected ? Color.White : Color.FromArgb(110, Paper);
                    if (r.Drop && enabled)
                    {
                        // A list: ▾ where the right arrow would be (←→ still step through it).
                        var drop = new RectangleF(vx + ValueW - 18, r.Y, 24, r.H);
                        DrawText(g, "▾", fValue, selected || IsHover(id) ? Color.White : dim, drop, CenterFmt());
                    }
                    else if (enabled)
                    {
                        var left = new RectangleF(vx - 6, r.Y, 24, r.H);
                        var right = new RectangleF(vx + ValueW - 18, r.Y, 24, r.H);
                        Tri(g, left.X + left.Width / 2, r.Y + r.H / 2, -1, IsHover(id + "<") ? Color.White : dim);
                        Tri(g, right.X + right.Width / 2, r.Y + r.H / 2, 1, IsHover(id + ">") ? Color.White : dim);
                        AddHot(left, id + "<", () => Change(r, -1), index);
                        AddHot(right, id + ">", () => Change(r, 1), index);
                    }
                    break;
                }
                case RowKind.Slider:
                {
                    // The game's options meter: thin ticks, the bright ones cut at the value; the number after it.
                    double v = S.Double(r.Key);
                    var track = new RectangleF(vx + 6, r.Y + r.H / 2 - 7, ValueW - 68, 14);
                    float t = (float)((v - r.Min) / (r.Max - r.Min));
                    t = Math.Max(0, Math.Min(1, t));
                    Color on = !enabled ? TextOff : selected ? Color.White : Paper;
                    Color off = selected ? Color.FromArgb(110, 0, 0, 0) : Color.FromArgb(70, 255, 255, 255);
                    Meter(g, track, t, on, off);
                    var number = new RectangleF(track.Right + 8, r.Y, vr.Right - track.Right - 8, r.H);
                    if (ClassicStyle)
                        Caps(g, r.Format(v), fValue, valColor, number, 0.6f, StringAlignment.Far);
                    else
                        using (var fmt = CenterFmt())
                        {
                            fmt.Alignment = StringAlignment.Far;
                            DrawText(g, r.Format(v), fReading, valColor, number, fmt);
                        }
                    AddHot(rr, id, null, index);
                    if (enabled)
                    {
                        var drag = new RectangleF(track.X - 8, r.Y, track.Width + 16, r.H);
                        Hot h = AddHot(drag, id + "~", null, index);
                        h.Drag = px =>
                        {
                            double f = Math.Max(0, Math.Min(1, (px - track.X) / track.Width));
                            SetSlider(r, r.Min + f * (r.Max - r.Min));
                        };
                    }
                    break;
                }
                case RowKind.Text:
                {
                    // A field: the slanted plate (the box itself is the real text box, over it).
                    var box = new RectangleF(vx, r.Y + 5, ValueW, r.H - 10);
                    bool focused = r.Box != null && r.Box.Focused;
                    FieldPlate(g, box, selected, focused);
                    if (snapshotting)
                    {
                        // DrawToBitmap leaves the real text boxes out: paint the text.
                        string t = S[r.Key];
                        bool empty = t.Length == 0;
                        if (empty && r.Placeholder != null)
                        {
                            t = r.Placeholder();
                        }
                        DrawText(g, t, fSmall, empty ? TextOff : TextLight, new RectangleF(box.X + TextBoxInset, box.Y, box.Width - TextBoxInset - 10, box.Height),
                            new StringFormat { LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter, FormatFlags = StringFormatFlags.NoWrap });
                    }
                    AddHot(rr, id, () => Change(r, 0), index);
                    break;
                }
                case RowKind.Bind:
                    DrawBind(g, r, index, id, selected || capturing == r, valColor);
                    break;
                case RowKind.Button:
                {
                    // An action: its name in capitals at the right with an arrow, as the game's "change >".
                    var br = new RectangleF(vx, r.Y + 5, ValueW, r.H - 10);
                    bool hb = IsHover(id + "!");
                    Color bc = !enabled ? TextOff : hb || selected ? Color.White : Paper;
                    string bt = L.T(r.ButtonText()) + "  ›";
                    Caps(g, bt, fValue, bc, new RectangleF(br.X, br.Y, br.Width - 6, br.Height), 1.4f, StringAlignment.Far);
                    if (hb && enabled && !selected)
                    {
                        float uw = CapsWidth(g, bt, fValue, 1.4f);
                        Line(g, Blood, br.Right - 6 - uw, br.Bottom - 4, br.Right - 6, br.Bottom - 4, 2f);
                    }
                    AddHot(rr, id, null, index);
                    AddHot(br, id + "!", () => Change(r, 0), index);
                    break;
                }
            }
        }

        void DrawButtonGlyph(Graphics g, float x, float cy, string letter, Color color)
        {
            var r = new RectangleF(x, cy - 10, 20, 20);
            using (var b = new SolidBrush(PaperHi))
            {
                g.FillEllipse(b, r);
            }
            DrawText(g, letter, fBack, InkDeep, new RectangleF(r.X, r.Y + 0.5f, r.Width, r.Height), CenterFmt());
        }

        void DrawBumper(Graphics g, float x, float cy, string text)
        {
            var r = new RectangleF(x, cy - 10, 28, 20);
            FillRound(g, Color.FromArgb(30, 255, 255, 255), r, 6);
            OutlineRound(g, Hairline, r, 6);
            Caps(g, text, fBack, Paper, r, 0.6f);
        }

        // A keyboard key: a hairline keycap sized to its caption. Returns its width.
        float KeyCapWidth(Graphics g, string text)
        {
            return Math.Max(20, CapsWidth(g, text, fBack, 0.6f) + 14);
        }

        void DrawKeyCap(Graphics g, float x, float cy, string text)
        {
            var r = new RectangleF(x, cy - 10, KeyCapWidth(g, text), 20);
            FillRound(g, Color.FromArgb(30, 255, 255, 255), r, 6);
            OutlineRound(g, Hairline, r, 6);
            Caps(g, text, fBack, Paper, r, 0.6f);
        }

        // Hint line at the bottom, like the game's "(A) Select (B) Back": keyboard keys, or the
        // controller's buttons while the controller was the last thing used.
        void DrawHints(Graphics g)
        {
            // The game's way: the gamepad's buttons at the bottom right only while the gamepad is in use; with the
            // mouse and keyboard a plain BACK (Esc) there instead.
            if (padInput)
            {
                bool ach = tab == AchievementsTab;
                PadHints(g, W - 40, 626,
                    ach ? new[] { new[] { "B" } } : new[] { new[] { "LB", "RB" }, new[] { "A" }, new[] { "B" } },
                    ach ? new[] { L.T("Back") } : new[] { L.T("Tabs"), L.T("Select"), L.T("Back") },
                    ach ? new Action[] { () => SetScreen(UiScreen.Main) } : new Action[] { null, () => Change(SelectedRow(), 0), () => SetScreen(UiScreen.Main) });
            }
            else
            {
                TextButton(g, L.T("BACK"), W - 40, 626, "back_text", () => SetScreen(UiScreen.Main), "ESC");
            }
        }

        // The old hint line (keyboard keys or gamepad buttons at the bottom left), kept for the install screen.
        void DrawKeyHints(Graphics g)
        {
            float cy = 630;
            var fmt = new StringFormat { LineAlignment = StringAlignment.Center };
            Color tc = Color.FromArgb(186, 168, 158);
            bool pad = padInput;
            string[][] keys = pad
                ? new[] { new[] { "LB", "RB" }, new[] { "A" }, new[] { "B" } }
                : new[] { new[] { "Q", "E" }, new[] { "ENTER" }, new[] { "ESC" } };
            string[] labels = { L.T("Tabs"), L.T("Select"), L.T("Back") };
            Action[] acts = { null, () => Change(SelectedRow(), 0), () => SetScreen(UiScreen.Main) };
            const float gap = 6, labelGap = 8, groupGap = 30;

            // Widths first, to centre the line under the column.
            var widths = new float[keys.Length];
            float total = 0;
            for (int i = 0; i < keys.Length; i++)
            {
                float w = 0;
                foreach (string k in keys[i])
                {
                    w += (pad ? (k.Length == 1 ? 18 : 28) : KeyCapWidth(g, k)) + gap;
                }
                w += labelGap - gap + g.MeasureString(labels[i], fHint).Width;
                widths[i] = w;
                total += w + (i > 0 ? groupGap : 0);
            }
            float x = 28;
            for (int i = 0; i < keys.Length; i++)
            {
                float x0 = x;
                foreach (string k in keys[i])
                {
                    if (!pad)
                    {
                        DrawKeyCap(g, x, cy, k);
                        x += KeyCapWidth(g, k) + gap;
                    }
                    else if (k.Length == 1)
                    {
                        DrawButtonGlyph(g, x, cy, k, k == "A" ? Color.FromArgb(76, 150, 60) : Color.FromArgb(190, 56, 50));
                        x += 18 + gap;
                    }
                    else
                    {
                        DrawBumper(g, x, cy, k);
                        x += 28 + gap;
                    }
                }
                x += labelGap - gap;
                DrawText(g, labels[i], fHint, tc, new RectangleF(x, cy - 10, 80, 20), fmt);
                if (acts[i] != null)
                {
                    AddHot(new RectangleF(x0 - 2, cy - 14, widths[i] + 4, 28), "hint" + i, acts[i]);
                }
                x = x0 + widths[i] + groupGap;
            }
        }

        void DrawToast(Graphics g)
        {
            if (toast == null)
            {
                return;
            }
            SizeF sz = g.MeasureString(toast, fLabel);
            float w = Math.Min(W - 40, sz.Width + 40);
            float y = screen == UiScreen.Main ? ArtBottom - 46 : 556;
            var tr = new RectangleF((W - w) / 2, y, w, 32);
            FillRound(g, Color.FromArgb(245, InkDeep), tr, 16);
            OutlineRound(g, toastBad ? Crimson : Color.FromArgb(120, Accent), tr, 16);
            DrawText(g, toast, fLabel, toastBad ? Crimson : PaperHi, tr, CenterFmt());
        }
    }

    static class Program
    {
        [DllImport("user32.dll")]
        static extern bool SetProcessDPIAware();

        [STAThread]
        static void Main()
        {
            try
            {
                SetProcessDPIAware();
            }
            catch
            {
            }
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            // Debug: --snapshot=<png> [--screen=main|settings] [--tab=N] [--sel=N] renders the window to a file without
            // showing it; --dump-args=<file> [--host=<ip>] writes the game command line; --probe=<file> runs the
            // host search and writes the found IP (or "none").
            string[] args = Environment.GetCommandLineArgs();
            Func<string, string> opt = name => args.Where(a => a.StartsWith("--" + name + "=")).Select(a => a.Substring(name.Length + 3)).FirstOrDefault();
            // The play time tracker (Playtime.Track): no window, nothing else.
            int trackPid;
            if (int.TryParse(opt("track"), NumberStyles.Integer, CultureInfo.InvariantCulture, out trackPid))
            {
                Playtime.RunTracker(trackPid, opt("track-store"));
                return;
            }
            // --pretend-version=<ver>: this launcher's version as if it were <ver> (versions.json then replaces it).
            if (opt("pretend-version") != null)
            {
                Updates.Current = opt("pretend-version").TrimStart('v', 'V');
            }
            string snap = opt("snapshot");
            string dump = opt("dump-args");
            string probe = opt("probe");
            if (dump != null)
            {
                File.WriteAllText(dump, Game.CommandLine(new Settings(), opt("host")));
                return;
            }
            Manifest.Source = opt("manifest"); // --manifest=<file or url>: versions.json from there
            Cpu.PretendNoAvx2 = args.Contains("--pretend-no-avx2");
            Updates.AfterUpdate = opt("after-update"); // given by the launcher this one replaced
            // --check-update=<file>: reads versions.json, writes what this launcher would do with it.
            string check = opt("check-update");
            if (check != null)
            {
                Manifest.Data m = Manifest.Fetch();
                var sb = new System.Text.StringBuilder();
                if (m == null)
                {
                    sb.AppendLine("none: " + Manifest.Error);
                }
                else
                {
                    sb.AppendLine("launcher " + Updates.Current + " -> " + (m.Launcher == null ? "-" : m.Launcher.Version) +
                        (Updates.LauncherMismatch(m) ? " replace" : " keep"));
                    Updates.Installed inst = Updates.InstalledGame();
                    sb.AppendLine("cpu avx2 " + Cpu.HasAvx2() + ", default branch " + (m.DefaultBranch() == null ? "-" : m.DefaultBranch().Id));
                    sb.AppendLine("installed " + (inst == null ? "unknown" : inst.Branch + " " + inst.Version));
                    foreach (Manifest.Branch b in m.Branches)
                    {
                        sb.AppendLine("branch " + b.Id + (b.Runs ? "" : " (needs avx2)") + ": " +
                            string.Join(", ", b.Versions.Select(v => v.Version).ToArray()));
                    }
                }
                File.WriteAllText(check, sb.ToString());
                return;
            }
            // --update-game=<log> [--branch=<id>] [--version=<ver>]: downloads and installs that build (default: the
            // latest of the chosen branch) without the window, logging the steps.
            string updateGame = opt("update-game");
            if (updateGame != null)
            {
                Action<string> log = s => File.AppendAllText(updateGame, s + Environment.NewLine);
                try
                {
                    Manifest.Data m = Manifest.Fetch();
                    if (m == null)
                    {
                        log("no versions.json: " + Manifest.Error);
                        return;
                    }
                    var st = new Settings();
                    Manifest.Branch br = m.Find(opt("branch") ?? st["game_branch"]) ?? m.DefaultBranch();
                    Manifest.GameBuild b = br == null ? null : opt("version") != null ? br.Find(opt("version")) : br.Latest;
                    if (b == null)
                    {
                        log("no such build");
                        return;
                    }
                    log("installing " + b.Branch + " " + b.Version + " from " + b.Url);
                    int lastPct = -1;
                    string zip = Updates.DownloadGame(b, (done, total) =>
                    {
                        int pct = total > 0 ? (int)(done * 10 / total) * 10 : -1;
                        if (pct != lastPct)
                        {
                            lastPct = pct;
                            log("download " + pct + "% (" + done + " of " + total + ")");
                        }
                    }, () => false);
                    Updates.InstallGame(b, zip, p => { });
                    log("OK");
                }
                catch (Exception ex)
                {
                    log("ERROR " + ex.Message);
                }
                return;
            }
            if (probe != null)
            {
                string found = Discovery.FindHost(new Settings()["host_ip"].Trim(), 1200);
                File.WriteAllText(probe, found ?? "none");
                return;
            }
            // --install=<log> --src=<path>[;<path>...]: install from these sources without the window
            // (DLC goes to the real user data folder).
            string install = opt("install");
            if (install != null)
            {
                string result = "OK";
                try
                {
                    string dir = Path.GetDirectoryName(Game.Find(new Settings()));
                    InstallSource game = null, update = null;
                    var dlc = new List<InstallSource>();
                    foreach (string path in (opt("src") ?? "").Split(new[] { ';' }, StringSplitOptions.RemoveEmptyEntries))
                    {
                        InstallSource src = Installer.Probe(dir, path);
                        File.AppendAllText(install, src.Kind + ": " + src.Caption + "\r\n");
                        if (src.Kind == "game") game = src;
                        else if (src.Kind == "tu") update = src;
                        else dlc.Add(src);
                    }
                    string last = null;
                    Installer.Run(dir, game, update, dlc, (name, p) =>
                    {
                        if (name != last)
                        {
                            File.AppendAllText(install, name + "\r\n");
                            last = name;
                        }
                    }, () => false);
                }
                catch (Exception ex)
                {
                    result = "ERROR " + ex.Message;
                }
                File.AppendAllText(install, result + "\r\n");
                return;
            }
            LauncherForm.NoAutoUpdate = snap != null;
            Updates.NotesFile = opt("notes-file"); // --notes-file=<md>: the release notes from a file (with --snapshot: shown)
            LauncherForm.LogoFile = opt("logo-file");
            LauncherForm.LogoAlign = opt("logo-align") ?? LauncherForm.LogoAlign;
            float.TryParse(opt("logo-width") ?? LauncherForm.LogoWidth.ToString(CultureInfo.InvariantCulture), NumberStyles.Float, CultureInfo.InvariantCulture, out LauncherForm.LogoWidth);
            float.TryParse(opt("logo-gap") ?? LauncherForm.LogoGap.ToString(CultureInfo.InvariantCulture), NumberStyles.Float, CultureInfo.InvariantCulture, out LauncherForm.LogoGap);
            float.TryParse(opt("fade") ?? LauncherForm.LogoFade.ToString(CultureInfo.InvariantCulture), NumberStyles.Float, CultureInfo.InvariantCulture, out LauncherForm.LogoFade);
            int.TryParse(opt("fade-mid") ?? LauncherForm.LogoFadeMid.ToString(CultureInfo.InvariantCulture), out LauncherForm.LogoFadeMid);
            var form = new LauncherForm();
            if (opt("bench") != null)
            {
                form.Bench(opt("bench"));
                return;
            }
            if (snap != null)
            {
                form.padInput = opt("hints") == "pad"; // --hints=pad: the controller's buttons in the hints
                form.SnapshotDrop = args.Contains("--drop");
                if (opt("hover") != null) // --hover=<id>: drawn as if the mouse were over that item (net_lan...)
                {
                    form.SnapshotHover = opt("hover");
                }
                int t = 0, sl = 0;
                int.TryParse(opt("tab"), out t);
                int.TryParse(opt("sel"), out sl);
                // --update-ui=downloading|installing|failed[:<0..1>] (with --manifest): the update window in that state.
                string ui = opt("update-ui");
                if (ui != null)
                {
                    string[] parts = ui.Split(':');
                    double p = 0.4;
                    if (parts.Length > 1)
                    {
                        double.TryParse(parts[1], NumberStyles.Float, CultureInfo.InvariantCulture, out p);
                    }
                    form.SnapshotUpdate(parts[0] == "installing" ? LauncherForm.UpdState.Installing
                        : parts[0] == "failed" ? LauncherForm.UpdState.Failed : LauncherForm.UpdState.Downloading, p);
                }
                if (Updates.NotesFile != null)
                {
                    form.SnapshotNotes();
                }
                UiScreen scr = opt("screen") == "settings" ? UiScreen.Settings : opt("screen") == "install" ? UiScreen.Install : UiScreen.Main;
                form.Snapshot(snap, t, sl, scr, opt("ask"));
                return;
            }
            Application.Run(form);
        }
    }
}
