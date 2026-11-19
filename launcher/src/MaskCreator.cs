using System;
using System.Diagnostics;
using System.IO;
using System.Reflection;

namespace AO40Launcher
{
    static class MaskCreator
    {
        const string Program = "AO40MaskCreator.exe";
        static readonly string[] Files =
        {
            Program, "Microsoft.Web.WebView2.Core.dll", "Microsoft.Web.WebView2.Wpf.dll", "WebView2Loader.dll",
            "editor/index.html", "editor/localization.js", "editor/app.js", "editor/shapes.js", "editor/preview3d.js",
        };

        public static string Title { get { return L.Code == "ru" ? "Редактор масок" : "Mask Creator"; } }

        public static void Open(string assets)
        {
            var assembly = Assembly.GetExecutingAssembly();
            string root = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "AO40Launcher", "MaskCreator", assembly.ManifestModule.ModuleVersionId.ToString("N"));
            foreach (string file in Files)
            {
                string destination = Path.Combine(root, file);
                if (File.Exists(destination)) continue;
                Directory.CreateDirectory(Path.GetDirectoryName(destination));
                string temporary = destination + "." + Guid.NewGuid().ToString("N") + ".tmp";
                try
                {
                    using (var resource = assembly.GetManifestResourceStream("AO40Launcher.MaskCreator/" + file))
                    using (var output = File.Create(temporary))
                        resource.CopyTo(output);
                    try { File.Move(temporary, destination); }
                    catch (IOException) { if (!File.Exists(destination)) throw; }
                }
                finally
                {
                    File.Delete(temporary);
                }
            }
            string args = Game.Quote(Path.GetFullPath(assets)) + " " + Game.Quote(L.Code);
            using (Process.Start(new ProcessStartInfo(Path.Combine(root, Program), args)
            {
                UseShellExecute = false,
                WorkingDirectory = root,
            })) { }
        }
    }
}
