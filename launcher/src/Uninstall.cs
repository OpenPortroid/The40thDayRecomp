using System;
using System.Windows.Forms;

namespace AO40Launcher
{
    // Choices that ask first, and removing the game.
    sealed partial class LauncherForm
    {
        // A choice row's new value: asks first if the row wants to (false: not set now, maybe after the
        // question), then sets it.
        bool SetChoice(Row r, string v)
        {
            if (r.ConfirmOn != null && v != S[r.Key])
            {
                Confirm c = r.ConfirmOn(v);
                if (c != null)
                {
                    c.OnOk = _ =>
                    {
                        ApplyChoice(r, v);
                        S.Save();
                        LayoutRows();
                    };
                    Ask(c);
                    return false;
                }
            }
            ApplyChoice(r, v);
            return true;
        }

        void ApplyChoice(Row r, string v)
        {
            S[r.Key] = v;
            SaveSharedSetting(r.Key);
            if (r.Key == "language")
            {
                LanguageChanged();
            }
        }

        // Debug (--snapshot with --ask=uninstall): that question open.
        public void SnapshotAsk(string what)
        {
            if (what == "shaders")
            {
                Ask(ShaderPrecompileQuestion(null));
            }
            else if (what == "uninstall")
            {
                Ask(new Confirm
                {
                    Title = "UNINSTALL THE GAME", Danger = true, Ok = "UNINSTALL", Check = "Also delete the saves and achievements",
                    Text = L.F("The game files will be deleted from {0} ({1}). To play again, install the game from your copy. " +
                               "Downloadable content stays in Documents.", @"C:\Games\ArmyOfTwo40thDay\assets", "7.5" + L.T(" GB")),
                });
            }
        }

        void Uninstall()
        {
            if (gameExe == null)
            {
                ShowToast(L.T("Game not found"), true);
                return;
            }
            if (Game.IsRunning())
            {
                ShowToast(L.T("Close the game first."), true);
                return;
            }
            string dir = GameDir;
            Ask(new Confirm
            {
                Title = "UNINSTALL THE GAME",
                Text = L.F("The game files will be deleted from {0} ({1}). To play again, install the game from your copy. " +
                           "Downloadable content stays in Documents.", Installer.AssetsDir(dir), Installer.Size(Installer.InstalledBytes(dir))),
                Check = "Also delete the saves and achievements",
                Ok = "UNINSTALL",
                Danger = true,
                OnOk = saves => DoUninstall(dir, saves),
            });
        }

        void DoUninstall(string dir, bool saves)
        {
            if (Game.IsRunning())
            {
                ShowToast(L.T("Close the game first."), true);
                return;
            }
            Cursor = Cursors.WaitCursor;
            string error = null;
            try
            {
                Installer.Uninstall(dir);
                if (saves)
                {
                    UserData.DeleteSaves();
                }
            }
            catch (Exception ex)
            {
                error = ex.Message;
            }
            finally
            {
                Cursor = Cursors.Default;
            }
            RefreshInstalled();
            RefreshStats();
            LayoutRows();
            if (error != null)
            {
                ShowToast(L.F("Could not delete everything: {0}", error), true);
            }
            else
            {
                ShowToast(L.T(saves ? "The game and the saves are deleted" : "The game is uninstalled, the saves are kept"), false);
            }
        }
    }
}
