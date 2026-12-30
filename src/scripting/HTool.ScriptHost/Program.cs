// HTool.ScriptHost — runs user C# scripts against HTool.Scripting in a
// separate process, plus built-in list/translate/rotate-demo/telemetry commands.
// No external NuGet packages: a user script is compiled by `dotnet build` of a
// generated temporary project that only references HTool.Scripting (BCL only).
// Honest limit: a separate process + timeout + captured output is NOT a full
// OS sandbox. Scripts are ordinary C# with the user's privileges; only run
// scripts you trust. See ../README.md.
using System.Diagnostics;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using HTool.Scripting;

return await ScriptHostApp.RunAsync(args);

internal static class ScriptHostApp
{
    public static async Task<int> RunAsync(string[] args)
    {
        if (args.Length == 0 || args[0] is "-h" or "--help" or "help")
        {
            PrintHelp();
            return args.Length == 0 ? 2 : 0;
        }

        try
        {
            return args[0].ToLowerInvariant() switch
            {
                "list" => ListCommand(args),
                "translate" => TranslateCommand(args),
                "rotate-demo" => RotateDemoCommand(args),
                "telemetry" => TelemetryCommand(args),
                "run" => await RunScriptCommandAsync(args),
                _ => UnknownCommand(args[0]),
            };
        }
        catch (Exception ex) when (ex is ScsArchiveException or SiiParseException
                                       or FileNotFoundException or DirectoryNotFoundException
                                       or FormatException or TelemetryException
                                       or UnauthorizedAccessException)
        {
            Console.Error.WriteLine($"error: {ex.Message}");
            return 1;
        }
    }

    private static int UnknownCommand(string command)
    {
        Console.Error.WriteLine($"error: unknown command '{command}'.");
        PrintHelp();
        return 2;
    }

    private static void PrintHelp()
    {
        Console.WriteLine("""
            HTool.ScriptHost — C# scripting host for HTool (ETS2 tools)

            Usage:
              HTool.ScriptHost list <archive.scs> [--tool <extractor>] [--cache <dir>]
              HTool.ScriptHost translate <file.sii> [out.json]
              HTool.ScriptHost rotate-demo [out.json]
              HTool.ScriptHost telemetry
              HTool.ScriptHost run <script.cs> [--allow <dir>]... [--timeout <seconds>]
                                               [--tool <extractor>] [--keep-temp] [-- <script args>...]

            list       Lists entries of a ZIP .scs natively; HashFS .scs via external
                       extractor (scs-extract/Extractor/scs_packer, see README).
            translate  Parses textual SII/def, translates to typed DTOs, emits JSON.
            rotate-demo Rotates a demo model node 90 degrees and emits JSON.
            telemetry  Prints one JSON snapshot from the native SCS SDK telemetry
                       plugin (env HTOOL_TELEMETRY_FILE, Windows mapping
                       Local\HToolTelemetry, or POSIX shm /htool-telemetry),
                       or declares it absent. C# stays external to the game.
            run        Compiles and runs a user .cs script in a separate process
                       (generated temp project, no NuGet packages, timeout,
                       captured stdout/stderr, sandbox working directory).
                       --allow grants folders to ScriptContext.FromEnvironment().
            """);
    }

    // ------------------------------------------------------------ list
    private static int ListCommand(string[] args)
    {
        if (args.Length < 2)
        {
            Console.Error.WriteLine("error: usage: list <archive.scs> [--tool <extractor>] [--cache <dir>]");
            return 2;
        }
        string? tool = OptionValue(args, "--tool");
        string? cache = OptionValue(args, "--cache");
        var options = new ScsArchiveOptions { ExternalToolPath = tool, CacheDirectory = cache };
        using ScsArchive archive = ScsArchive.Open(args[1], options);
        Console.WriteLine($"archive: {archive.ArchivePath}");
        Console.WriteLine($"kind: {archive.Kind}");
        Console.WriteLine($"sha256: {archive.Sha256}");
        Console.WriteLine($"entries: {archive.Entries.Count(e => !e.IsDirectory)}");
        foreach (ScsEntry entry in archive.Entries)
            Console.WriteLine(entry.IsDirectory ? $"  [dir] {entry.Path}" : $"  {entry.Size,12}  {entry.Path}");
        return 0;
    }

    // ------------------------------------------------------------ translate
    private static int TranslateCommand(string[] args)
    {
        if (args.Length < 2)
        {
            Console.Error.WriteLine("error: usage: translate <file.sii> [out.json]");
            return 2;
        }
        SiiDocument doc = SiiDocument.ParseFile(args[1]);
        IReadOnlyList<DefObject> objects = DefTranslator.Translate(doc);
        string json = DefTranslator.ToJson(objects);
        if (args.Length >= 3)
        {
            File.WriteAllText(args[2], json);
            Console.WriteLine($"translated {objects.Count} unit(s) -> {args[2]}");
            foreach (DefObject obj in objects)
                Console.WriteLine($"  {obj.ClassName} : {obj.UnitName} [{DefTranslator.CategoryOf(obj.ClassName)}] " +
                                  $"attrs={obj.Attributes.Count} unknown={obj.UnknownAttributes.Count}");
        }
        else
        {
            Console.WriteLine(json);
        }
        return 0;
    }

    // ------------------------------------------------------------ rotate-demo
    private static int RotateDemoCommand(string[] args)
    {
        var scene = new SceneGraph("truck");
        ModelNode cab = scene.Add(new ModelNode("cab",
            Transform3D.FromEulerDegrees(new Vector3D(0, 1.2, 0), 0, 0, 0)));
        ModelNode mirror = cab.AddChild(new ModelNode("mirror_left",
            Transform3D.FromPosition(new Vector3D(1.1, 0.6, -0.4))));

        Vector3D before = mirror.WorldPosition;
        cab.RotateEulerDegrees(0, 90, 0); // yaw the cab 90 degrees
        Vector3D after = mirror.WorldPosition;
        (double pitch, double yaw, double roll) = cab.Transform.Rotation.EulerDegrees;

        var node = new JsonObject
        {
            ["node"] = mirror.Name,
            ["parent"] = cab.Name,
            ["rotationDegrees"] = new JsonObject { ["pitchX"] = pitch, ["yawY"] = yaw, ["rollZ"] = roll },
            ["worldBefore"] = Vec(before),
            ["worldAfter"] = Vec(after),
        };
        string json = node.ToJsonString(new JsonSerializerOptions { WriteIndented = true });
        if (args.Length >= 2)
        {
            File.WriteAllText(args[1], json);
            Console.WriteLine($"rotate-demo -> {args[1]}");
        }
        Console.WriteLine(json);
        return 0;

        static JsonObject Vec(Vector3D v) => new() { ["x"] = v.X, ["y"] = v.Y, ["z"] = v.Z };
    }

    // ------------------------------------------------------------ telemetry
    private static int TelemetryCommand(string[] args)
    {
        if (!TelemetryClient.TryOpenDefault(out TelemetryClient? client, out string reason))
        {
            // Declared absent, machine-readable on stdout, reason on stderr.
            Console.WriteLine(new JsonObject
            {
                ["telemetry"] = "absent",
                ["reason"] = reason,
            }.ToJsonString(new JsonSerializerOptions { WriteIndented = true }));
            Console.Error.WriteLine($"telemetry absent: {reason}");
            return 1;
        }
        using (client)
        {
            TelemetrySnapshot snapshot = client!.ReadSnapshot();
            Console.Error.WriteLine($"telemetry source: {client.SourceDescription}");
            Console.WriteLine(snapshot.ToJson());
            return 0;
        }
    }

    // ------------------------------------------------------------ run script
    private static async Task<int> RunScriptCommandAsync(string[] args)
    {
        if (args.Length < 2)
        {
            Console.Error.WriteLine("error: usage: run <script.cs> [--allow <dir>]... [--timeout <seconds>] [-- <script args>...]");
            return 2;
        }
        string scriptPath = Path.GetFullPath(args[1]);
        if (!File.Exists(scriptPath))
        {
            Console.Error.WriteLine($"error: script not found: {scriptPath}");
            return 2;
        }

        var allowed = new List<string>();
        double timeoutSeconds = 30;
        bool keepTemp = false;
        var scriptArgs = new List<string>();
        for (int i = 2; i < args.Length; i++)
        {
            switch (args[i])
            {
                case "--allow" when i + 1 < args.Length:
                    allowed.Add(Path.GetFullPath(args[++i]));
                    break;
                case "--timeout" when i + 1 < args.Length:
                    timeoutSeconds = double.Parse(args[++i], System.Globalization.CultureInfo.InvariantCulture);
                    break;
                case "--keep-temp":
                    keepTemp = true;
                    break;
                case "--":
                    scriptArgs.AddRange(args.Skip(i + 1));
                    i = args.Length;
                    break;
                default:
                    scriptArgs.Add(args[i]);
                    break;
            }
        }
        if (allowed.Count == 0)
            allowed.Add(Path.GetDirectoryName(scriptPath) ?? Directory.GetCurrentDirectory());

        string? scriptingProject = FindScriptingProject();
        if (scriptingProject is null)
        {
            Console.Error.WriteLine("error: cannot locate HTool.Scripting.csproj " +
                "(searched upward from the host binary and the current folder; " +
                "set HTOOL_SCRIPTING_DIR to the src/scripting folder).");
            return 2;
        }

        string sandbox = Path.Combine(Path.GetTempPath(), "htool-script-" + Guid.NewGuid().ToString("N"));
        string projectDir = Path.Combine(sandbox, "project");
        string workDir = Path.Combine(sandbox, "work");
        Directory.CreateDirectory(projectDir);
        Directory.CreateDirectory(workDir);
        try
        {
            File.Copy(scriptPath, Path.Combine(projectDir, "Program.cs"));
            File.WriteAllText(Path.Combine(projectDir, "UserScript.csproj"), $$"""
                <Project Sdk="Microsoft.NET.Sdk">
                  <PropertyGroup>
                    <OutputType>Exe</OutputType>
                    <TargetFramework>net8.0</TargetFramework>
                    <ImplicitUsings>enable</ImplicitUsings>
                    <Nullable>enable</Nullable>
                    <LangVersion>latest</LangVersion>
                    <AssemblyName>UserScript</AssemblyName>
                    <!-- No PackageReference: BCL + HTool.Scripting only, offline restore. -->
                  </PropertyGroup>
                  <ItemGroup>
                    <ProjectReference Include="{{scriptingProject}}" />
                  </ItemGroup>
                </Project>
                """);
            // Clear NuGet sources: proves/builds with zero external packages.
            File.WriteAllText(Path.Combine(projectDir, "nuget.config"), """
                <?xml version="1.0" encoding="utf-8"?>
                <configuration>
                  <packageSources>
                    <clear />
                  </packageSources>
                </configuration>
                """);

            string dotnet = FindDotnet();
            Console.Error.WriteLine($"[scripthost] building {Path.GetFileName(scriptPath)} ...");
            ProcessResult build = await RunProcessAsync(dotnet,
                new[] { "build", "-c", "Release", "--nologo", "-v", "q", projectDir },
                workDir, TimeSpan.FromMinutes(3), environment: null);
            if (build.TimedOut)
            {
                Console.Error.WriteLine("[scripthost] build timed out.");
                return 2;
            }
            if (build.ExitCode != 0)
            {
                Console.Error.WriteLine("[scripthost] build failed:");
                Console.Error.Write(build.Stdout);
                Console.Error.Write(build.Stderr);
                return 2;
            }

            string dll = Path.Combine(projectDir, "bin", "Release", "net8.0", "UserScript.dll");
            var env = new Dictionary<string, string>
            {
                ["HTOOL_ALLOWED_ROOTS"] = string.Join(Path.PathSeparator, allowed),
                ["HTOOL_SCRIPT_TIMEOUT_SECONDS"] = timeoutSeconds.ToString(System.Globalization.CultureInfo.InvariantCulture),
                ["HTOOL_SCRIPT_PATH"] = scriptPath,
            };
            // Preserve telemetry file passthrough for scripts that read it.
            string? telemetryFile = Environment.GetEnvironmentVariable(TelemetryClient.EnvironmentVariable);
            if (!string.IsNullOrWhiteSpace(telemetryFile))
                env[TelemetryClient.EnvironmentVariable] = telemetryFile;

            var runArgs = new List<string> { dll };
            runArgs.AddRange(scriptArgs);
            ProcessResult run = await RunProcessAsync(dotnet, runArgs, workDir,
                TimeSpan.FromSeconds(timeoutSeconds), env);

            Console.Write(run.Stdout);
            if (run.Stderr.Length > 0) Console.Error.Write(run.Stderr);
            if (run.TimedOut)
            {
                Console.Error.WriteLine($"[scripthost] script timed out after {timeoutSeconds}s and was killed.");
                return 124;
            }
            return run.ExitCode;
        }
        finally
        {
            if (keepTemp)
                Console.Error.WriteLine($"[scripthost] sandbox kept at {sandbox}");
            else
            {
                try { Directory.Delete(sandbox, recursive: true); } catch { /* best effort */ }
            }
        }
    }

    private sealed record ProcessResult(int ExitCode, string Stdout, string Stderr, bool TimedOut);

    private static async Task<ProcessResult> RunProcessAsync(string fileName, IReadOnlyList<string> arguments,
        string workingDirectory, TimeSpan timeout, IReadOnlyDictionary<string, string>? environment)
    {
        var psi = new ProcessStartInfo
        {
            FileName = fileName,
            UseShellExecute = false,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            CreateNoWindow = true,
            WorkingDirectory = workingDirectory,
        };
        foreach (string arg in arguments) psi.ArgumentList.Add(arg);
        if (environment is not null)
            foreach ((string key, string value) in environment) psi.Environment[key] = value;

        using var process = new Process { StartInfo = psi };
        var stdout = new StringBuilder();
        var stderr = new StringBuilder();
        const int cap = 4 * 1024 * 1024;
        process.OutputDataReceived += (_, e) => AppendCapped(stdout, e.Data, cap);
        process.ErrorDataReceived += (_, e) => AppendCapped(stderr, e.Data, cap);
        process.Start();
        process.BeginOutputReadLine();
        process.BeginErrorReadLine();

        using var cts = new CancellationTokenSource(timeout);
        bool timedOut = false;
        try
        {
            await process.WaitForExitAsync(cts.Token);
        }
        catch (OperationCanceledException)
        {
            timedOut = true;
            try { process.Kill(entireProcessTree: true); } catch { /* already gone */ }
            await process.WaitForExitAsync();
        }
        // Flush async readers.
        process.WaitForExit();
        lock (stdout) lock (stderr)
            return new ProcessResult(timedOut ? -1 : process.ExitCode, stdout.ToString(), stderr.ToString(), timedOut);
    }

    private static void AppendCapped(StringBuilder sb, string? line, int cap)
    {
        if (line is null) return;
        lock (sb)
        {
            if (sb.Length < cap) sb.AppendLine(line);
            else if (sb.Length < cap + 64) sb.AppendLine("[output truncated by HTool.ScriptHost]");
        }
    }

    private static string FindDotnet()
    {
        string? configured = Environment.GetEnvironmentVariable("HTOOL_DOTNET");
        if (!string.IsNullOrWhiteSpace(configured)) return configured;
        // When the host itself runs under `dotnet HTool.ScriptHost.dll`, the
        // runtime host path points at the dotnet executable.
        string? hostPath = Environment.GetEnvironmentVariable("DOTNET_HOST_PATH");
        if (!string.IsNullOrWhiteSpace(hostPath) && File.Exists(hostPath)) return hostPath;
        string processPath = Environment.ProcessPath ?? "";
        if (Path.GetFileNameWithoutExtension(processPath).Equals("dotnet", StringComparison.OrdinalIgnoreCase))
            return processPath;
        return "dotnet"; // resolve via PATH
    }

    private static string? FindScriptingProject()
    {
        var candidates = new List<string>();
        string? envDir = Environment.GetEnvironmentVariable("HTOOL_SCRIPTING_DIR");
        if (!string.IsNullOrWhiteSpace(envDir)) candidates.Add(envDir);
        candidates.Add(AppContext.BaseDirectory);
        candidates.Add(Directory.GetCurrentDirectory());

        foreach (string start in candidates)
        {
            string? dir = Path.GetFullPath(start);
            for (int depth = 0; depth < 8 && dir is not null; depth++)
            {
                string direct = Path.Combine(dir, "HTool.Scripting", "HTool.Scripting.csproj");
                if (File.Exists(direct)) return direct;
                string nested = Path.Combine(dir, "src", "scripting", "HTool.Scripting", "HTool.Scripting.csproj");
                if (File.Exists(nested)) return nested;
                dir = Path.GetDirectoryName(dir);
            }
        }
        return null;
    }

    private static string? OptionValue(string[] args, string name)
    {
        for (int i = 0; i + 1 < args.Length; i++)
            if (args[i].Equals(name, StringComparison.OrdinalIgnoreCase))
                return args[i + 1];
        return null;
    }
}
