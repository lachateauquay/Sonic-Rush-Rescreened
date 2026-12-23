using System;
using System.IO;
using System.IO.Compression;
using System.Diagnostics;
using System.Reflection;
using System.Windows.Forms;
using System.Drawing;
using System.Threading.Tasks;
using System.Runtime.InteropServices;

[assembly: AssemblyVersion("0.9.1.0")]
[assembly: AssemblyInformationalVersion("0.9.1-beta")]

class Launcher : Form {
    static readonly string Home = Path.GetDirectoryName(Application.ExecutablePath);
    readonly TextBox rom = new TextBox { ReadOnly = true, Width = 432, AccessibleName = "ROM file" };
    readonly Button browse = new Button { Text = "Browse...", Width = 110, Height = 32 };
    readonly Button build = new Button { Text = "Build APK", Width = 130, Height = 36, Enabled = false };
    readonly Button folder = new Button { Text = "Show APK", Width = 120, Height = 36, Visible = false };
    readonly Label status = new Label { Size = new Size(552, 78) };
    readonly ProgressBar progress = new ProgressBar { Width = 552, Height = 10 };
    readonly ComboBox target = new ComboBox { Width = 250, DropDownStyle = ComboBoxStyle.DropDownList, AccessibleName = "Build for:" };
    readonly Label requirements = new Label { AutoSize = true };
    readonly Label phase = new Label { AutoSize = true };
    static readonly string[] Targets = {"android","windows","both","android-armv7"};
    bool busy;

    Launcher() {
        Text = "Sonic Rush Rescreened - Builder";
        Font = new Font("Segoe UI", 10);
        AutoScaleMode = AutoScaleMode.Dpi;
        StartPosition = FormStartPosition.CenterScreen;
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = false;
        ClientSize = new Size(600, 270);
        Add(new Label { Text = "Sonic Rush Rescreened", Font = new Font(Font.FontFamily, 17, FontStyle.Bold), AutoSize = true }, 20, 16);
        Add(new Label { Text = "Choose a Sonic Rush USA revision 0 ROM (.nds, 64 MiB).   CRC32: 3D630830", AutoSize = true }, 22, 62);
        Add(rom, 24, 94);
        Add(browse, 466, 90);
        Add(new Label { Text = "Build for:", AutoSize = true }, 22, 142);
        Add(target, 104, 139);
        Add(requirements, 22, 179);
        Add(progress, 24, 213);
        Add(phase, 22, 232);
        Add(status, 22, 256);
        status.Height = 48;
        Add(folder, 316, 213);
        Add(build, 446, 213);
        target.Items.AddRange(new object[] {"Android (ARM64)", "Windows (x64)", "Both", "Android (ARMv7, experimental)"});
        target.SelectedIndexChanged += delegate {
            int index = target.SelectedIndex;
            build.Text = new[] {"Build APK", "Build ZIP", "Build both", "Build APK"}[index];
            folder.Text = new[] {"Show APK", "Show ZIP", "Open folder", "Show APK"}[index];
            requirements.Text = "Requires a " + new[] {"1.6 GiB", "400 MiB", "1.7 GiB", "1.6 GiB"}[index] +
                                " download and 15 GiB of free space.";
            folder.Visible = false;
            SetExpanded(false);
        };
        target.SelectedIndex = 0;
        browse.Click += delegate {
            using (var picker = new OpenFileDialog { Title = "Choose a ROM", Filter = "Nintendo DS ROM (*.nds)|*.nds" }) {
                if (picker.ShowDialog(this) != DialogResult.OK) return;
                SelectRom(picker.FileName);
                build.Focus();
            }
        };
        build.Click += Build;
        folder.Click += delegate {
            var file = new[] {"Rush-ARM64.apk", "Sonic-Rush-Rescreened-PC.zip", "", "Rush-ARMv7.apk"}[target.SelectedIndex];
            Process.Start("explorer.exe", target.SelectedIndex == 2 ? Home :
                          "/select,\"" + Path.Combine(Home, file) + "\"");
        };
        FormClosing += (sender, e) => {
            if (busy && e.CloseReason == CloseReason.UserClosing) {
                e.Cancel = true;
                MessageBox.Show(this, "Wait for the build to finish before closing.", Text);
            }
        };
        AcceptButton = build;
        Shown += async delegate {
            string candidate = await Task.Run(() => FindRom(Home));
            if (!IsDisposed && candidate != null && rom.Text.Length == 0) SelectRom(candidate);
        };
    }

    static string FindRom(string directory) {
        try {
            foreach (string path in Directory.EnumerateFiles(directory, "*.nds")) {
                try {
                    if (new FileInfo(path).Length != 67108864) continue;
                    using (var file = File.OpenRead(path))
                    using (var sha = System.Security.Cryptography.SHA256.Create()) {
                        if (BitConverter.ToString(sha.ComputeHash(file)).Replace("-", "").ToLowerInvariant()
                            == "9fb3c797f08fd69d7f52f1266d2f0ab6c37727a3b4e808910d5d5a9599b26986") return path;
                    }
                } catch (IOException) {} catch (UnauthorizedAccessException) {}
            }
        } catch (IOException) {} catch (UnauthorizedAccessException) {}
        return null;
    }

    void SelectRom(string path) {
        rom.Text = path;
        rom.SelectionStart = rom.Text.Length;
        rom.ScrollToCaret();
        build.Enabled = true;
        folder.Visible = false;
        progress.Value = 0;
        status.Text = "";
        SetExpanded(false);
    }

    void SetExpanded(bool expanded) {
        phase.Visible = status.Visible = progress.Visible = expanded;
        build.Top = folder.Top = expanded ? status.Bottom + 6 : progress.Top;
        ClientSize = new Size(ClientSize.Width, build.Bottom + 21);
    }

    void Add(Control control, int x, int y) {
        control.Location = new Point(x,y);
        Controls.Add(control);
    }

    bool Agreement(string root) {
        using (var dialog = new Form { Text = "Android SDK agreement", Font = Font, ClientSize = new Size(650, 460),
                StartPosition = FormStartPosition.CenterParent, MinimizeBox = false, MinimumSize = new Size(400,300) }) {
            var terms = new TextBox { Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical,
                Dock = DockStyle.Fill, Text = File.ReadAllText(Path.Combine(root,"android-sdk-license.txt")).Replace("\r\n","\n").Replace("\n","\r\n") };
            var actions = new FlowLayoutPanel { Dock = DockStyle.Bottom, Height = 52, FlowDirection = FlowDirection.RightToLeft };
            var cancel = new Button { Text = "Cancel", DialogResult = DialogResult.Cancel, AutoSize = true };
            actions.Controls.Add(cancel);
            actions.Controls.Add(new Button { Text = "Accept and download", DialogResult = DialogResult.OK, AutoSize = true });
            dialog.CancelButton = cancel;
            dialog.Controls.Add(terms);
            dialog.Controls.Add(actions);
            dialog.Shown += delegate { terms.Select(0,0); };
            return dialog.ShowDialog(this) == DialogResult.OK;
        }
    }

    async void Build(object sender, EventArgs e) {
        string input = rom.Text;
        int index = target.SelectedIndex;
        string platform = Targets[index];
        busy = true;
        target.Enabled = false;
        phase.Text = index == 1 ? "Building Windows ZIP" : "Building Android Apk";
        SetExpanded(true);
        browse.Enabled = build.Enabled = folder.Visible = false;
        progress.Value = 0;
        progress.Style = ProgressBarStyle.Marquee;
        status.Text = "Preparing build files...";
        try {
            await Task.Run(() => Run(input, this, platform));
            phase.Text = "Build complete";
            status.Text = new[] {"Install Rush-ARM64.apk. Keep the APK private and save KEEP FOR UPDATES.jks.", "Extract Sonic-Rush-Rescreened-PC.zip to play. Keep this ZIP private.",
                                 "Keep the APK and Windows ZIP private. Save KEEP FOR UPDATES.jks.", "Install Rush-ARMv7.apk. Keep the APK private and save KEEP FOR UPDATES.jks."}[index];
            folder.Visible = true;
        } catch (Exception error) {
            phase.Text = "Build stopped";
            status.Text = error.Message;
        } finally {
            progress.Style = ProgressBarStyle.Blocks;
            progress.Value = folder.Visible ? 100 : 0;
            target.Enabled = true;
            busy = false;
            browse.Enabled = build.Enabled = true;
        }
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern bool DefineDosDevice(uint flags, string name, string target);

    // MinGW drops quotes around paths with spaces. Map just this private
    // working directory, never the user's ROM or the signing key directory.
    static string MapWork(string path) {
        int used = GetLogicalDrives();
        for (char letter = 'Z'; letter >= 'D'; --letter) {
            if ((used & (1 << (letter - 'A'))) != 0) continue;
            string drive = letter + ":";
            if (DefineDosDevice(9, drive, @"\??\" + path)) return drive;
        }
        throw new IOException("A free drive letter is required for the temporary build folder.");
    }

    [DllImport("kernel32.dll")]
    static extern int GetLogicalDrives();

    static void Run(string input, Launcher window, string platform) {
        if (Array.IndexOf(Targets, platform) < 0)
            throw new ArgumentException("Choose android, android-armv7, windows or both.");
        Directory.CreateDirectory(Home);
        using (File.Open(Path.Combine(Home, "build.lock"), FileMode.OpenOrCreate, FileAccess.Write, FileShare.None)) {
            var physical = Path.Combine(Home, "w" + Guid.NewGuid().ToString("N").Substring(0,8));
            Directory.CreateDirectory(physical);
            string drive = null;
            string root = null;
            try {
                drive = MapWork(physical);
                root = Directory.CreateDirectory(Path.Combine(drive + @"\", Path.GetFileName(physical))).FullName;
                using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("payload"))
                using (var zip = new ZipArchive(stream)) zip.ExtractToDirectory(root);
                bool gui = window != null;
                var info = new ProcessStartInfo {
                    FileName = Path.Combine(root, @"python\python.exe"),
                    WorkingDirectory = root, UseShellExecute = false, CreateNoWindow = gui,
                    RedirectStandardInput = gui, RedirectStandardOutput = gui, RedirectStandardError = gui,
                    Arguments = "-X utf8 -u recomp/windows/builder.py \"" + Path.Combine(Home, ".") + "\" \"" + input + "\"" + " " + platform + (gui ? " --gui" : "")
                };
                string temp = Directory.CreateDirectory(Path.Combine(root, "tmp")).FullName;
                string user = Directory.CreateDirectory(Path.Combine(root, "user")).FullName;
                foreach (string name in new [] { "TMP", "TEMP", "TMPDIR" }) info.EnvironmentVariables[name] = temp;
                foreach (string name in new [] { "HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "ANDROID_USER_HOME", "XDG_CACHE_HOME" })
                    info.EnvironmentVariables[name] = user;
                info.EnvironmentVariables["PSModuleAnalysisCachePath"] = Path.Combine(user, "pscache");
                info.EnvironmentVariables["POWERSHELL_TELEMETRY_OPTOUT"] = "1";
                info.EnvironmentVariables["JAVA_TOOL_OPTIONS"] = "-XX:-UsePerfData \"-Duser.home=" + user + "\" \"-Djava.io.tmpdir=" + temp + "\"";
                if (gui) info.StandardOutputEncoding = info.StandardErrorEncoding = System.Text.Encoding.UTF8;
                using (var process = Process.Start(info)) {
                    if (gui) {
                        var errors = process.StandardError.ReadToEndAsync();
                        string line;
                        while ((line = process.StandardOutput.ReadLine()) != null) {
                            if (line == "@sdk-license") {
                                bool accepted = (bool)window.Invoke(new Func<bool>(() => window.Agreement(root)));
                                process.StandardInput.WriteLine(accepted ? "YES" : "NO");
                            } else {
                                window.Invoke(new Action(() => {
                                    if (line == "Building Android Apk" || line == "Building Windows ZIP") {
                                        window.phase.Text = line;
                                        window.status.Text = "";
                                    } else window.status.Text = line;
                                }));
                            }
                        }
                        process.WaitForExit();
                        if (process.ExitCode != 0) throw new Exception(errors.Result.Trim().Length > 0 ? errors.Result.Trim() : "Build failed. Check build.log.");
                    } else {
                        process.WaitForExit();
                        if (process.ExitCode != 0) throw new Exception("Build failed.");
                    }
                }
            } finally {
                try {
                    if (root != null) Directory.Delete(root, true);
                } catch (IOException e) { Console.Error.WriteLine(e.Message); }
                finally { if (drive != null) DefineDosDevice(15, drive, @"\??\" + physical); }
                try { Directory.Delete(physical); }
                catch (IOException e) { Console.Error.WriteLine(e.Message); }
            }
        }
    }

    [DllImport("kernel32.dll")]
    static extern bool AttachConsole(int pid);

    [STAThread]
    static int Main(string[] args) {
        if (args.Length == 0) {
            Application.EnableVisualStyles();
            Application.Run(new Launcher());
            return 0;
        }
        AttachConsole(-1);
        try { Run(Path.GetFullPath(args[0]), null, args.Length > 1 ? args[1].ToLowerInvariant() : "android"); return 0; }
        catch (Exception e) { Console.Error.WriteLine(e.Message); return 1; }
    }
}
