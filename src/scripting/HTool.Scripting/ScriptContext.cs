// HTool.Scripting — cooperative script context: logging, filesystem access
// limited to allowed roots, time/output budgets.
// Honest limit: this is NOT an OS sandbox. A user script is ordinary C#
// running in its own process (see HTool.ScriptHost); ScriptContext only
// constrains code that voluntarily goes through this API. Real isolation
// would need OS mechanisms (separate user, containers, AppContainer, ...).
using System.Diagnostics;

namespace HTool.Scripting;

public sealed class ScriptContextOptions
{
    /// <summary>Folders the script may read/write through this context.</summary>
    public IReadOnlyList<string> AllowedRoots { get; init; } = Array.Empty<string>();
    public TimeSpan Timeout { get; init; } = TimeSpan.FromSeconds(30);
    public int MaxOutputChars { get; init; } = 256 * 1024;
    public int MaxLogEntries { get; init; } = 10_000;
}

public sealed record ScriptLogEntry(DateTimeOffset Time, string Level, string Message);

public sealed class ScriptContext
{
    private readonly ScriptContextOptions _options;
    private readonly List<string> _roots;
    private readonly List<ScriptLogEntry> _log = new();
    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private int _outputChars;

    public ScriptContext(ScriptContextOptions? options = null)
    {
        _options = options ?? new ScriptContextOptions();
        _roots = _options.AllowedRoots.Select(r => Path.GetFullPath(r)).ToList();
    }

    /// <summary>Builds a context from the environment set by HTool.ScriptHost
    /// (HTOOL_ALLOWED_ROOTS, HTOOL_SCRIPT_TIMEOUT_SECONDS).</summary>
    public static ScriptContext FromEnvironment()
    {
        string? rootsEnv = Environment.GetEnvironmentVariable("HTOOL_ALLOWED_ROOTS");
        var roots = string.IsNullOrWhiteSpace(rootsEnv)
            ? new List<string> { Directory.GetCurrentDirectory() }
            : rootsEnv.Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries).ToList();
        double seconds = double.TryParse(
            Environment.GetEnvironmentVariable("HTOOL_SCRIPT_TIMEOUT_SECONDS"),
            System.Globalization.NumberStyles.Float,
            System.Globalization.CultureInfo.InvariantCulture, out double s) ? s : 30;
        return new ScriptContext(new ScriptContextOptions
        {
            AllowedRoots = roots,
            Timeout = TimeSpan.FromSeconds(seconds),
        });
    }

    public IReadOnlyList<string> AllowedRoots => _roots;
    public IReadOnlyList<ScriptLogEntry> LogEntries => _log;
    public TimeSpan Elapsed => _clock.Elapsed;
    public TimeSpan Remaining => _options.Timeout - _clock.Elapsed;

    public void Log(string message) => Log("info", message);

    public void Log(string level, string message)
    {
        if (_log.Count >= _options.MaxLogEntries)
            throw new InvalidOperationException($"Script log limit ({_options.MaxLogEntries} entries) exceeded.");
        _log.Add(new ScriptLogEntry(DateTimeOffset.UtcNow, level, message));
        Console.WriteLine($"[{level}] {message}");
    }

    /// <summary>Writes to stdout through the output budget.</summary>
    public void WriteOutput(string text)
    {
        _outputChars += text.Length;
        if (_outputChars > _options.MaxOutputChars)
            throw new InvalidOperationException($"Script output limit ({_options.MaxOutputChars} chars) exceeded.");
        Console.Write(text);
    }

    /// <summary>Cooperative deadline check: scripts should call this in loops.
    /// The host process also enforces a hard timeout by killing the process.</summary>
    public void CheckDeadline()
    {
        if (_clock.Elapsed > _options.Timeout)
            throw new TimeoutException($"Script exceeded its time budget of {_options.Timeout}.");
    }

    public CancellationTokenSource CreateTimeoutTokenSource() =>
        new(_options.Timeout - _clock.Elapsed is { } remaining && remaining > TimeSpan.Zero
            ? remaining : TimeSpan.Zero);

    /// <summary>Canonicalises <paramref name="path"/> and verifies it stays inside
    /// an allowed root. Note: symlinks inside a root can still point outside —
    /// another reason this is a cooperative guard, not an OS sandbox.</summary>
    public string ResolveAllowedPath(string path)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        string full = Path.GetFullPath(path);
        foreach (string root in _roots)
        {
            string rootWithSep = root.EndsWith(Path.DirectorySeparatorChar)
                ? root : root + Path.DirectorySeparatorChar;
            if (full.StartsWith(rootWithSep, StringComparison.OrdinalIgnoreCase)
                || string.Equals(full, root, StringComparison.OrdinalIgnoreCase))
                return full;
        }
        throw new UnauthorizedAccessException(
            $"Path '{path}' is outside the allowed roots [{string.Join(", ", _roots)}]. " +
            "Pass --allow <dir> to HTool.ScriptHost to grant a folder.");
    }

    public string ReadText(string path) { CheckDeadline(); return File.ReadAllText(ResolveAllowedPath(path)); }
    public byte[] ReadBytes(string path) { CheckDeadline(); return File.ReadAllBytes(ResolveAllowedPath(path)); }

    public void WriteText(string path, string content)
    {
        CheckDeadline();
        string full = ResolveAllowedPath(path);
        Directory.CreateDirectory(Path.GetDirectoryName(full)!);
        File.WriteAllText(full, content);
    }

    public void WriteBytes(string path, byte[] content)
    {
        CheckDeadline();
        string full = ResolveAllowedPath(path);
        Directory.CreateDirectory(Path.GetDirectoryName(full)!);
        File.WriteAllBytes(full, content);
    }

    public bool Exists(string path) => File.Exists(ResolveAllowedPath(path)) || Directory.Exists(ResolveAllowedPath(path));
}
