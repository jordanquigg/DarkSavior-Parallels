// Standalone and RecompLauncher share the same portable build. The resource
// contains project sources only. The disc path never enters a web request.
using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Net;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Web.Script.Serialization;
using System.Windows.Forms;

[assembly: AssemblyTitle("Dark Savior: Parallels")]
[assembly: AssemblyProduct("Dark Savior: Parallels")]
[assembly: AssemblyDescription("Build the Windows player from your US Saturn disc")]

internal sealed class Builder {
    static readonly string Data = Environment.GetEnvironmentVariable("RECOMPLAUNCHER_DATA");
    internal static readonly string Home = Path.GetFullPath(
        String.IsNullOrWhiteSpace(Data) ? AppDomain.CurrentDomain.BaseDirectory : Data);
    internal static readonly string PC = Path.Combine(Home, "PC");
    internal static readonly string Player = Path.Combine(PC, "DarkSavior.exe");
    static readonly string Cache = Path.Combine(Home, String.IsNullOrWhiteSpace(Data) ? ".parallels" : @"cache\.parallels");
    static readonly string Source = Path.Combine(Cache, "src");
    static readonly string Python = Path.Combine(Cache, "python312");
    const string PyUrl = "https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip";
    const string PyHash = "4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3";
    internal static readonly string Log = Path.Combine(Cache, "build.log");
    internal static bool HasPlayer {
        get { return File.Exists(Player) && File.Exists(Path.Combine(PC,"SDL3.dll")) && File.Exists(Path.Combine(PC,"parallels.json")); }
    }
    sealed class Stamp {
        public string build {get;set;}
        public System.Collections.Generic.Dictionary<string,string> files {get;set;}
    }
    internal static bool IsCurrent() {
        if (!HasPlayer) return false;
        try {
            var marker=new JavaScriptSerializer().Deserialize<Stamp>(File.ReadAllText(Path.Combine(PC,"parallels.json")));
            using (var payload=Assembly.GetExecutingAssembly().GetManifestResourceStream("builder.zip"))
                if (Hash(payload)!=marker.build) return false;
            foreach (var name in new[]{"DarkSavior.exe","SDL3.dll"})
                using (var file=File.OpenRead(Path.Combine(PC,name)))
                    if (Hash(file)!=marker.files[name]) return false;
            return true;
        } catch (Exception) { return false; }
    }

    readonly Action<double,string> report;
    internal string Error = "";
    volatile bool cancel;
    internal void Cancel() { cancel = true; }
    internal Builder(Action<double,string> update) { report = update; }

    static string Hash(Stream data) {
        using (var sha = SHA256.Create())
            return BitConverter.ToString(sha.ComputeHash(data)).Replace("-","").ToLowerInvariant();
    }

    static bool Verified(string file) {
        if (!File.Exists(file)) return false;
        using (var stream = File.OpenRead(file)) return Hash(stream) == PyHash;
    }

    void Bootstrap() {
        string archive = Path.Combine(Cache, "python312.zip");
        if (!Verified(archive)) {
            report(.01,"Getting the portable Python runtime");
            string part = archive + ".part";
            ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
            var request = (HttpWebRequest)WebRequest.Create(PyUrl);
            request.UserAgent = "DarkSavior-Parallels";
            request.Timeout = request.ReadWriteTimeout = 60000;
            using (var response = request.GetResponse())
            using (var stream = response.GetResponseStream())
            using (var output = File.Create(part)) {
                byte[] buf = new byte[65536];
                int read;
                while ((read = stream.Read(buf,0,buf.Length)) != 0) {
                    if (cancel) throw new OperationCanceledException();
                    output.Write(buf,0,read);
                    if (output.Length > 12000000) throw new InvalidDataException("Unexpected Python package size.");
                }
            }
            if (!Verified(part))
                throw new InvalidDataException("The Python download failed its integrity check. Please retry.");
            if (File.Exists(archive)) File.Replace(part,archive,null);
            else File.Move(part,archive);
        }
        using (var stream = File.OpenRead(archive)) Extract(stream,Python);
        File.WriteAllText(Path.Combine(Python,"python312._pth"),"python312.zip\r\n.\r\n..\\src\r\n", Encoding.ASCII);
    }

    static void Extract(Stream stream, string root) {
        using (var zip = new ZipArchive(stream, ZipArchiveMode.Read, true)) {
            foreach (var entry in zip.Entries) {
                if (entry.Name.Length == 0) continue;
                var dest = Path.GetFullPath(Path.Combine(root,entry.FullName));
                if (!dest.StartsWith(root + Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException("Unexpected package path.");
                Directory.CreateDirectory(Path.GetDirectoryName(dest));
                using (var input = entry.Open())
                using (var output = File.Create(dest)) input.CopyTo(output);
            }
        }
    }

    internal static Process Play(string image, string[] extra) {
        if (!HasPlayer) throw new InvalidOperationException("Build the player from your disc before playing.");
        string args = String.IsNullOrEmpty(image) ? "" : "--cue " + Quote(image);
        foreach (string option in extra) args += " " + Quote(option);
        return Process.Start(new ProcessStartInfo(Player,args) {
            WorkingDirectory=PC, UseShellExecute=false
        });
    }

    // Pass individual Windows arguments directly. Never run a shell.
    static string Quote(string text) {
        var quoted = new StringBuilder("\"");
        int slashes = 0;
        foreach (char c in text) {
            if (c == '\\') { slashes++; continue; }
            quoted.Append('\\',c=='"' ? 2*slashes+1 : slashes);
            quoted.Append(c);
            slashes = 0;
        }
        return quoted.Append('\\',slashes*2).Append('"').ToString();
    }

    internal int Prepare(string image) {
        try {
            if (String.IsNullOrWhiteSpace(image) || !File.Exists(image))
                return Fail("wrong-input game Choose an existing US CUE, ISO or BIN file.",2);
            Directory.CreateDirectory(Cache);
            using (var guard = new FileStream(Path.Combine(Cache,"build.lock"), FileMode.OpenOrCreate,
                                              FileAccess.ReadWrite,FileShare.None)) {
                report(.01,"Preparing the local build");
                string revision;
                using (var payload = Assembly.GetExecutingAssembly().GetManifestResourceStream("builder.zip")) {
                    revision = Hash(payload);
                    payload.Position = 0;
                    Extract(payload, Source);
                }
                Bootstrap();
                if (cancel) throw new OperationCanceledException();
                string stop = Path.Combine(Cache,"cancel");
                if (File.Exists(stop)) File.Delete(stop);
                using (var worker = new Process()) {
                    var info = new ProcessStartInfo(Path.Combine(Python,"python.exe"),
                        "-X utf8 -B -u portable.py " + Quote(Path.GetFullPath(image)) + " " + revision + " " + Quote(PC));
                    info.WorkingDirectory = Source;
                    info.CreateNoWindow = true;
                    info.UseShellExecute = false;
                    info.RedirectStandardOutput = info.RedirectStandardError = true;
                    info.StandardOutputEncoding = info.StandardErrorEncoding = Encoding.UTF8;
                    worker.StartInfo = info;
                    var diagnostics = new StringBuilder();
                    worker.ErrorDataReceived += delegate(object sender, DataReceivedEventArgs e) {
                        if (e.Data != null) diagnostics.AppendLine(e.Data);
                    };
                    worker.OutputDataReceived += delegate(object sender, DataReceivedEventArgs e) {
                        if (String.IsNullOrWhiteSpace(e.Data)) return;
                        var line = e.Data.Split(new []{' '}, 3);
                        double value;
                        if (line.Length==3 && line[0]=="progress" &&
                            Double.TryParse(line[1],NumberStyles.Float,CultureInfo.InvariantCulture,out value)) {
                            report(value,line[2]);
                        } else if (e.Data.StartsWith("wrong-input game ")) Error = e.Data;
                        else if (e.Data.StartsWith("setup-error ")) Error = e.Data.Substring(12);
                    };
                    worker.Start();
                    worker.BeginErrorReadLine();
                    worker.BeginOutputReadLine();
                    while (!worker.WaitForExit(150)) {
                        if (cancel && !File.Exists(stop)) File.WriteAllText(stop,"cancel");
                    }
                    worker.WaitForExit();
                    if (worker.ExitCode == 0 && HasPlayer) return 0;
                    if (cancel) return Fail("Build cancelled. Your saved games are unchanged.",3);
                    if (diagnostics.Length > 0) File.AppendAllText(Log, diagnostics.ToString());
                    return Fail(Error.Length > 0 ? Error : "Could not build the player. Check .parallels/build.log.",
                                worker.ExitCode == 0 ? 1 : worker.ExitCode);
                }
            }
        } catch (OperationCanceledException) {
            return Fail("Build cancelled. Your saved games are unchanged.",3);
        } catch (WebException) {
            return Fail("Could not reach python.org. Check your connection and retry.",1);
        } catch (UnauthorizedAccessException) {
            return Fail("Extract the ZIP to a folder you can write to, then try again.",1);
        } catch (PathTooLongException) {
            return Fail("Extract the ZIP to a shorter folder path and try again.",1);
        } catch (IOException ex) {
            if ((ex.HResult & 65535)==32) return Fail("Another build is running in this folder. Close it and retry.",1);
            return Fail(ex.Message,1);
        } catch (Exception ex) { return Fail(ex.Message,1); }
    }

    int Fail(string message, int status) { Error = message; return status; }

    [STAThread]
    static int Main(string[] args) {
        if (args.Length > 0 && (args[0]=="--prepare" || args[0]=="--play")) {
            // The GUI executable has redirected pipes under RecompLauncher
            // and no Windows console whose code page we can change.
            Console.SetOut(new StreamWriter(Console.OpenStandardOutput(),new UTF8Encoding(false)) { AutoFlush=true });
            Console.SetError(new StreamWriter(Console.OpenStandardError(),new UTF8Encoding(false)) { AutoFlush=true });
            try {
                if (args.Length<3 || args[1]!="--game" || (args[0]=="--prepare" && args.Length!=3)) {
                    Console.Error.WriteLine("Use --prepare --game <file> or --play --game <file>.");
                    return 2;
                }
                if (args[0]=="--play") {
                    var extra = new string[args.Length-3];
                    Array.Copy(args,3,extra,0,extra.Length);
                    using (var game=Play(Path.GetFullPath(args[2]),extra)) {
                        game.WaitForExit();
                        return game.ExitCode;
                    }
                }
                var builder = new Builder((progress,line) =>
                    Console.WriteLine("progress {0} {1}",progress.ToString("0.0000",CultureInfo.InvariantCulture),line));
                int result = builder.Prepare(args[2]);
                if (result != 0) Console.WriteLine(builder.Error);
                return result;
            } catch(Exception ex) { Console.Error.WriteLine(ex.Message); return 1; }
        }
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Application.Run(new BuilderWindow(args.Length == 1 ? args[0] : null));
        return 0;
    }
}
