using System;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Security.Cryptography;
using System.Windows.Forms;

[assembly: AssemblyVersion("0.9.3.0")]
[assembly: AssemblyFileVersion("0.9.3.0")]
[assembly: AssemblyInformationalVersion("0.9.3-beta")]

static class RomPicker {
    static readonly string Home = AppDomain.CurrentDomain.BaseDirectory;
    const string Title = "Sonic Rush Rescreened";
    const string RomHash = "9fb3c797f08fd69d7f52f1266d2f0ab6c37727a3b4e808910d5d5a9599b26986";

    static bool ValidRom(string path) {
        if (!File.Exists(path) || new FileInfo(path).Length != 64 * 1024 * 1024) return false;
        using (var source = File.OpenRead(path))
        using (var sha = SHA256.Create())
            return BitConverter.ToString(sha.ComputeHash(source)).Replace("-", "").ToLowerInvariant() == RomHash;
    }

    static string ChooseRom() {
        using (var dialog = new OpenFileDialog { Title = "Choose a Sonic Rush USA ROM",
                   Filter = "Nintendo DS ROM (*.nds)|*.nds", InitialDirectory = Home }) {
            while (dialog.ShowDialog() == DialogResult.OK) {
                if (ValidRom(dialog.FileName)) return dialog.FileName;
                MessageBox.Show("Choose an unmodified Sonic Rush USA revision 0 ROM (64 MiB).",
                                Title, MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
            return null;
        }
    }

    static string Unpack(string id) {
        string cache = Path.Combine(Home, ".rescreened");
        string runtime = Path.Combine(cache, id);
        if (Directory.Exists(runtime)) return runtime;
        Directory.CreateDirectory(cache);
        string stage = Path.Combine(cache, Guid.NewGuid().ToString("N"));
        try {
            using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("payload"))
            using (var archive = new ZipArchive(stream)) archive.ExtractToDirectory(stage);
            Directory.Move(stage, runtime);
        } finally {
            if (Directory.Exists(stage)) Directory.Delete(stage, true);
        }
        return runtime;
    }

    static void Play(string requested) {
        string cachedRom = Path.Combine(Home, "game.nds");
        string rom = requested ?? (ValidRom(cachedRom) ? cachedRom : ChooseRom());
        if (rom == null) return;
        if (!ValidRom(rom)) throw new IOException("Choose an unmodified Sonic Rush USA revision 0 ROM.");
        string id;
        using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("runtime-id"))
        using (var reader = new StreamReader(stream)) id = reader.ReadToEnd().Trim();
        string runtime = Unpack(id);
        string marker = Path.Combine(Home, ".rescreened-art");
        if (rom != cachedRom || !File.Exists(marker) || File.ReadAllText(marker) != id ||
            !File.Exists(Path.Combine(Home, "viewport-art.bin")) ||
            !File.Exists(Path.Combine(Home, "lcd-font.bin")) ||
            !File.Exists(Path.Combine(Home, "desktop-bars.bin"))) {
            string target = Path.GetDirectoryName(cachedRom);
            var setup = new ProcessStartInfo {
                FileName = Path.Combine(runtime, "python", "python.exe"),
                Arguments = "-I \"runtime_art.py\" \"" + rom + "\" \"" + target + "\" --windows",
                WorkingDirectory = Path.Combine(runtime, "scripts"), CreateNoWindow = true,
                UseShellExecute = false, RedirectStandardError = true
            };
            using (var worker = Process.Start(setup)) {
                string error = worker.StandardError.ReadToEnd();
                worker.WaitForExit();
                if (worker.ExitCode != 0) throw new IOException(error.Length == 0 ? "Could not prepare artwork." : error);
            }
            File.WriteAllText(marker, id);
        }
        File.Copy(Path.Combine(runtime,"game.toml"),Path.Combine(Home,"game.toml"),true);
        using (var game = Process.Start(new ProcessStartInfo {
            FileName = Path.Combine(runtime, "RushRuntime.exe"), WorkingDirectory = Home,
            Arguments = "game.nds", UseShellExecute = false
        })) game.WaitForExit();
    }

    [STAThread]
    static int Main(string[] args) {
        Application.EnableVisualStyles();
        // Keep one writer for this portable folder and its save.
        try {
            using (File.Open(Path.Combine(Home,".rescreened.lock"), FileMode.OpenOrCreate,
                             FileAccess.Write,FileShare.None))
                Play(args.Length == 0 ? null : Path.GetFullPath(args[0]));
            return 0;
        } catch (Exception error) {
            MessageBox.Show(error.Message,Title,MessageBoxButtons.OK,MessageBoxIcon.Error);
            return 1;
        }
    }
}
