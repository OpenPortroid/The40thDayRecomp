using System;
using System.Collections.Generic;
using System.IO;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.Wpf;

namespace AO40MaskCreator
{
    static class Program
    {
        const string Host = "mask-creator.local";
        const string Editor = "https://" + Host + "/index.html";

        [STAThread]
        static void Main(string[] args)
        {
            if (args.Length != 1 || !Directory.Exists(args[0]))
            {
                MessageBox.Show("The game's assets folder could not be found.", "Mask Creator");
                return;
            }

            string assets = Path.GetFullPath(args[0]);
            var browser = new WebView2();
            var window = new Window
            {
                Title = "Mask Creator", Width = 1280, Height = 820, MinWidth = 720, MinHeight = 520,
                WindowStartupLocation = WindowStartupLocation.CenterScreen,
                Background = new SolidColorBrush(Color.FromRgb(20, 20, 20)),
                Content = new TextBlock
                {
                    Text = "Loading Mask Creator…", Margin = new Thickness(20),
                    Foreground = new SolidColorBrush(Color.FromRgb(243, 239, 232)),
                },
            };
            bool closed = false;
            window.Closed += (sender, e) =>
            {
                closed = true;
                browser.Dispose();
            };
            window.Loaded += async (sender, e) =>
            {
                try
                {
                    string profile = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                        "AO40Launcher", "MaskCreator", "Profile");
                    var environment = await CoreWebView2Environment.CreateAsync(null, profile);
                    if (closed) return;
                    window.Content = browser;
                    await browser.EnsureCoreWebView2Async(environment);
                    if (closed) return;

                    var core = browser.CoreWebView2;
                    core.Settings.AreHostObjectsAllowed = false;
                    core.Settings.AreDevToolsEnabled = false;
                    core.Settings.AreDefaultContextMenusEnabled = false;
                    core.SetVirtualHostNameToFolderMapping(Host, Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "editor"),
                        CoreWebView2HostResourceAccessKind.Deny);
                    core.NavigationStarting += (s, nav) => nav.Cancel = nav.Uri != Editor;
                    core.NewWindowRequested += (s, popup) => popup.Handled = true;
                    core.PermissionRequested += (s, permission) => permission.State = CoreWebView2PermissionState.Deny;
                    Task<object> meshTask = null;
                    core.WebMessageReceived += async (s, message) =>
                    {
                        if (message.Source != Editor || core.Source != Editor || message.WebMessageAsJson != "\"ready\"") return;
                        try
                        {
                            if (meshTask == null) meshTask = Task.Run(() => MaskMesh.Read(assets));
                            var mesh = await meshTask;
                            if (closed || core.Source != Editor) return;
                            var folder = environment.CreateWebFileSystemDirectoryHandle(assets, CoreWebView2FileSystemHandlePermission.ReadWrite);
                            var json = new JavaScriptSerializer().Serialize(new { type = "game-folder", maskMesh = mesh });
                            core.PostWebMessageAsJson(json, new List<object> { folder });
                        }
                        catch (Exception ex)
                        {
                            if (!closed) ShowError(window, ex);
                        }
                    };
                    core.Navigate(Editor);
                }
                catch (WebView2RuntimeNotFoundException)
                {
                    if (closed) return;
                    MessageBox.Show(window, "Install the Microsoft Edge WebView2 Runtime to use Mask Creator.",
                        "Mask Creator", MessageBoxButton.OK, MessageBoxImage.Error);
                    window.Close();
                }
                catch (Exception ex)
                {
                    if (!closed) ShowError(window, ex);
                }
            };
            new Application().Run(window);
        }

        static void ShowError(Window window, Exception error)
        {
            MessageBox.Show(window, error.Message, "Mask Creator", MessageBoxButton.OK, MessageBoxImage.Error);
            window.Close();
        }
    }
}
