// HTool.Scripting — reading .scs archives.
// ZIP-based .scs (PK\x03\x04) is read natively with System.IO.Compression,
// with zip-slip and decompression-bomb guards. HashFS (SCS# v1/v2) is NOT
// decrypted/decoded here: it is extracted through a configurable external
// tool (scs-extract / Extractor / scs_packer) run without a shell, with a
// timeout, into a SHA-256-keyed cache. No keys, no bypass.
using System.Diagnostics;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;

namespace HTool.Scripting;

public enum ScsArchiveKind
{
    Unknown,
    Zip,
    HashFsV1,
    HashFsV2,
    HashFsUnknownVersion,
}

public sealed record ScsEntry(string Path, long Size, long? CompressedSize, bool IsDirectory);

public sealed class ScsArchiveException : Exception
{
    public ScsArchiveException(string message) : base(message) { }
    public ScsArchiveException(string message, Exception inner) : base(message, inner) { }
}

public sealed class ScsArchiveOptions
{
    /// <summary>Explicit external extractor for HashFS. When null, PATH is searched
    /// for scs-extract, Extractor, scs_packer (and .exe variants).</summary>
    public string? ExternalToolPath { get; init; }
    /// <summary>Argument template for the external tool. Placeholders: {archive}, {output}.
    /// Different extractors take different arguments; adjust to your tool, e.g.
    /// scs_packer extract "{archive}" -root "{output}". Default: "{archive} {output}".</summary>
    public string ExternalToolArgumentsTemplate { get; init; } = "{archive} {output}";
    public TimeSpan ExternalToolTimeout { get; init; } = TimeSpan.FromMinutes(5);
    /// <summary>Cache root for extracted HashFS archives. Default: temp/htool-scs-cache.</summary>
    public string? CacheDirectory { get; init; }
    public int MaxEntries { get; init; } = 200_000;
    public long MaxEntryBytes { get; init; } = 512L * 1024 * 1024;
    public long MaxTotalBytes { get; init; } = 4L * 1024 * 1024 * 1024;
    /// <summary>Max uncompressed/compressed ratio per entry (anti decompression-bomb).</summary>
    public double MaxCompressionRatio { get; init; } = 1000.0;
}

public sealed class ScsArchive : IDisposable
{
    private readonly ScsArchiveOptions _options;
    private readonly ZipArchive? _zip;
    private readonly FileStream? _zipStream;
    private readonly string? _extractedRoot; // HashFS cache folder
    private readonly List<ScsEntry> _entries;
    private bool _disposed;

    public string ArchivePath { get; }
    public ScsArchiveKind Kind { get; }
    public IReadOnlyList<ScsEntry> Entries => _entries;
    /// <summary>SHA-256 of the archive file (hex). Also the HashFS cache key.</summary>
    public string Sha256 { get; }

    private ScsArchive(string path, ScsArchiveKind kind, string sha256, ScsArchiveOptions options,
        List<ScsEntry> entries, ZipArchive? zip = null, FileStream? zipStream = null, string? extractedRoot = null)
    {
        ArchivePath = path; Kind = kind; Sha256 = sha256; _options = options;
        _entries = entries; _zip = zip; _zipStream = zipStream; _extractedRoot = extractedRoot;
    }

    // ------------------------------------------------------------ detection
    public static ScsArchiveKind DetectKind(ReadOnlySpan<byte> head)
    {
        if (head.Length >= 4 && head[0] == (byte)'P' && head[1] == (byte)'K'
            && ((head[2] == 0x03 && head[3] == 0x04)   // local file header
                || (head[2] == 0x05 && head[3] == 0x06) // empty archive
                || (head[2] == 0x07 && head[3] == 0x08))) // spanned
            return ScsArchiveKind.Zip;

        if (head.Length >= 6 && head[0] == (byte)'S' && head[1] == (byte)'C'
            && head[2] == (byte)'S' && head[3] == (byte)'#')
        {
            ushort version = (ushort)(head[4] | (head[5] << 8)); // u16 LE
            return version switch
            {
                1 => ScsArchiveKind.HashFsV1,
                2 => ScsArchiveKind.HashFsV2,
                _ => ScsArchiveKind.HashFsUnknownVersion,
            };
        }
        return ScsArchiveKind.Unknown;
    }

    public static ScsArchiveKind DetectKind(string path)
    {
        using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        Span<byte> head = stackalloc byte[16];
        int read = fs.Read(head);
        return DetectKind(head[..read]);
    }

    public static string ComputeSha256(string path)
    {
        using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        return Convert.ToHexString(SHA256.HashData(fs)).ToLowerInvariant();
    }

    // ------------------------------------------------------------ opening
    public static ScsArchive Open(string path, ScsArchiveOptions? options = null)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        options ??= new ScsArchiveOptions();
        if (!File.Exists(path))
            throw new ScsArchiveException($"Archive not found: {path}");
        string fullPath = Path.GetFullPath(path);
        ScsArchiveKind kind = DetectKind(fullPath);
        string sha = ComputeSha256(fullPath);

        return kind switch
        {
            ScsArchiveKind.Zip => OpenZip(fullPath, sha, options),
            ScsArchiveKind.HashFsV1 or ScsArchiveKind.HashFsV2 => OpenHashFs(fullPath, kind, sha, options),
            ScsArchiveKind.HashFsUnknownVersion => throw new ScsArchiveException(
                $"{path}: HashFS (SCS#) with an unknown version. Extract it with an up-to-date official/community tool and mount the folder instead."),
            _ => throw new ScsArchiveException(
                $"{path}: unrecognised archive magic (expected PK\\x03\\x04 ZIP or SCS# HashFS)."),
        };
    }

    private static ScsArchive OpenZip(string path, string sha, ScsArchiveOptions options)
    {
        var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        ZipArchive zip;
        try { zip = new ZipArchive(stream, ZipArchiveMode.Read, leaveOpen: false); }
        catch (Exception ex)
        {
            stream.Dispose();
            throw new ScsArchiveException($"{path}: invalid ZIP archive: {ex.Message}", ex);
        }

        var entries = new List<ScsEntry>();
        long total = 0;
        try
        {
            if (zip.Entries.Count > options.MaxEntries)
                throw new ScsArchiveException($"{path}: too many entries ({zip.Entries.Count} > {options.MaxEntries}).");
            foreach (ZipArchiveEntry e in zip.Entries)
            {
                string normalized = NormalizeEntryPath(e.FullName);
                bool isDir = normalized.EndsWith('/') || e.Name.Length == 0;
                if (!isDir)
                {
                    ValidateEntryPath(normalized, path);
                    if (e.Length > options.MaxEntryBytes)
                        throw new ScsArchiveException($"{path}: entry '{normalized}' too large ({e.Length} > {options.MaxEntryBytes} bytes).");
                    if (e.CompressedLength > 0 && (double)e.Length / e.CompressedLength > options.MaxCompressionRatio)
                        throw new ScsArchiveException($"{path}: entry '{normalized}' exceeds the anti-bomb compression ratio ({options.MaxCompressionRatio}).");
                    total += e.Length;
                    if (total > options.MaxTotalBytes)
                        throw new ScsArchiveException($"{path}: total uncompressed size exceeds {options.MaxTotalBytes} bytes.");
                }
                entries.Add(new ScsEntry(normalized.TrimEnd('/'), e.Length, e.CompressedLength, isDir));
            }
        }
        catch
        {
            zip.Dispose();
            throw;
        }
        return new ScsArchive(path, ScsArchiveKind.Zip, sha, options, entries, zip, stream);
    }

    private static ScsArchive OpenHashFs(string path, ScsArchiveKind kind, string sha, ScsArchiveOptions options)
    {
        string cacheRoot = options.CacheDirectory
            ?? Path.Combine(Path.GetTempPath(), "htool-scs-cache");
        string cacheDir = Path.Combine(cacheRoot, sha);
        string marker = Path.Combine(cacheDir, ".htool-complete");

        if (!File.Exists(marker))
        {
            string? tool = FindExternalTool(options.ExternalToolPath);
            if (tool is null)
                throw new ScsArchiveException(
                    $"{path}: HashFS {(kind == ScsArchiveKind.HashFsV1 ? "v1" : "v2")} archive. " +
                    "HTool.Scripting does not decode HashFS natively and uses no keys/bypass: " +
                    "configure ScsArchiveOptions.ExternalToolPath (scs-extract / Extractor / scs_packer) " +
                    "or extract the archive yourself and mount the folder in VirtualFileSystem.");

            Directory.CreateDirectory(cacheRoot);
            string staging = Path.Combine(cacheRoot, sha + ".tmp-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(staging);
            try
            {
                RunExternalTool(tool, options, path, staging);
                File.WriteAllText(Path.Combine(staging, ".htool-complete"),
                    $"archive={path}\nsha256={sha}\nkind={kind}\ntool={tool}\n");
                if (Directory.Exists(cacheDir)) Directory.Delete(cacheDir, recursive: true);
                Directory.Move(staging, cacheDir);
            }
            catch
            {
                try { if (Directory.Exists(staging)) Directory.Delete(staging, recursive: true); } catch { /* best effort */ }
                throw;
            }
        }

        var entries = new List<ScsEntry>();
        long total = 0;
        foreach (string file in Directory.EnumerateFiles(cacheDir, "*", SearchOption.AllDirectories))
        {
            string rel = NormalizeEntryPath(Path.GetRelativePath(cacheDir, file));
            if (rel == ".htool-complete") continue;
            ValidateEntryPath(rel, path);
            long size = new FileInfo(file).Length;
            if (size > options.MaxEntryBytes)
                throw new ScsArchiveException($"{path}: extracted entry '{rel}' too large ({size} > {options.MaxEntryBytes} bytes).");
            total += size;
            if (total > options.MaxTotalBytes)
                throw new ScsArchiveException($"{path}: total extracted size exceeds {options.MaxTotalBytes} bytes.");
            entries.Add(new ScsEntry(rel, size, null, IsDirectory: false));
            if (entries.Count > options.MaxEntries)
                throw new ScsArchiveException($"{path}: too many extracted entries (> {options.MaxEntries}).");
        }
        entries.Sort((a, b) => string.Compare(a.Path, b.Path, StringComparison.OrdinalIgnoreCase));
        return new ScsArchive(path, kind, sha, options, entries, extractedRoot: cacheDir);
    }

    internal static string? FindExternalTool(string? configured)
    {
        if (!string.IsNullOrWhiteSpace(configured))
        {
            if (File.Exists(configured)) return Path.GetFullPath(configured);
            // A bare name may still resolve through PATH.
            return FindOnPath(configured)
                ?? throw new ScsArchiveException($"Configured HashFS extractor not found: {configured}");
        }
        foreach (string name in new[] { "scs-extract", "Extractor", "scs_packer" })
        {
            string? found = FindOnPath(name) ?? FindOnPath(name + ".exe");
            if (found is not null) return found;
        }
        return null;
    }

    private static string? FindOnPath(string name)
    {
        if (name.Contains(Path.DirectorySeparatorChar) || name.Contains(Path.AltDirectorySeparatorChar))
            return File.Exists(name) ? Path.GetFullPath(name) : null;
        string? pathEnv = Environment.GetEnvironmentVariable("PATH");
        if (string.IsNullOrEmpty(pathEnv)) return null;
        foreach (string dir in pathEnv.Split(Path.PathSeparator))
        {
            if (string.IsNullOrWhiteSpace(dir)) continue;
            string candidate = Path.Combine(dir, name);
            if (File.Exists(candidate)) return candidate;
        }
        return null;
    }

    private static void RunExternalTool(string tool, ScsArchiveOptions options, string archive, string outputDir)
    {
        var psi = new ProcessStartInfo
        {
            FileName = tool,
            UseShellExecute = false, // never through a shell: no injection via paths
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            CreateNoWindow = true,
            WorkingDirectory = outputDir,
        };
        foreach (string arg in SplitTemplate(options.ExternalToolArgumentsTemplate, archive, outputDir))
            psi.ArgumentList.Add(arg);

        using var process = new Process { StartInfo = psi };
        var stdout = new StringBuilder();
        var stderr = new StringBuilder();
        process.OutputDataReceived += (_, e) => AppendCapped(stdout, e.Data);
        process.ErrorDataReceived += (_, e) => AppendCapped(stderr, e.Data);
        try { process.Start(); }
        catch (Exception ex)
        {
            throw new ScsArchiveException($"Failed to start HashFS extractor '{tool}': {ex.Message}", ex);
        }
        process.BeginOutputReadLine();
        process.BeginErrorReadLine();

        int timeoutMs = (int)Math.Min(options.ExternalToolTimeout.TotalMilliseconds, int.MaxValue);
        if (!process.WaitForExit(timeoutMs))
        {
            try { process.Kill(entireProcessTree: true); } catch { /* already gone */ }
            throw new ScsArchiveException(
                $"HashFS extractor '{tool}' timed out after {options.ExternalToolTimeout}. stderr: {Tail(stderr)}");
        }
        process.WaitForExit(); // flush async readers
        if (process.ExitCode != 0)
            throw new ScsArchiveException(
                $"HashFS extractor '{tool}' exited with code {process.ExitCode}. stderr: {Tail(stderr)} stdout: {Tail(stdout)}");
    }

    private static void AppendCapped(StringBuilder sb, string? line)
    {
        if (line is null) return;
        lock (sb) { if (sb.Length < 64 * 1024) sb.AppendLine(line); }
    }

    private static string Tail(StringBuilder sb)
    {
        lock (sb)
        {
            string s = sb.ToString().Trim();
            return s.Length <= 2000 ? s : "…" + s[^2000..];
        }
    }

    /// <summary>Splits an argument template honouring double quotes, substituting
    /// {archive} and {output}. Each token becomes one argv entry (no shell).</summary>
    internal static IReadOnlyList<string> SplitTemplate(string template, string archive, string output)
    {
        var args = new List<string>();
        var current = new StringBuilder();
        bool inQuotes = false, hasToken = false;
        for (int i = 0; i < template.Length; i++)
        {
            char c = template[i];
            if (c == '"') { inQuotes = !inQuotes; hasToken = true; continue; }
            if (!inQuotes && char.IsWhiteSpace(c))
            {
                if (hasToken || current.Length > 0) { args.Add(current.ToString()); current.Clear(); hasToken = false; }
                continue;
            }
            current.Append(c);
            hasToken = true;
        }
        if (hasToken || current.Length > 0) args.Add(current.ToString());
        return args.Select(a => a.Replace("{archive}", archive).Replace("{output}", output)).ToList();
    }

    // ------------------------------------------------------------ reading
    public bool Contains(string entryPath)
    {
        string n = NormalizeEntryPath(entryPath).TrimEnd('/');
        return _entries.Any(e => !e.IsDirectory && string.Equals(e.Path, n, StringComparison.OrdinalIgnoreCase));
    }

    public byte[] ReadEntry(string entryPath)
    {
        ObjectDisposedException.ThrowIf(_disposed, this);
        string n = NormalizeEntryPath(entryPath).TrimEnd('/');
        ValidateEntryPath(n, ArchivePath);

        if (_zip is not null)
        {
            ZipArchiveEntry entry = _zip.Entries.FirstOrDefault(e =>
                    string.Equals(NormalizeEntryPath(e.FullName).TrimEnd('/'), n, StringComparison.OrdinalIgnoreCase))
                ?? throw new ScsArchiveException($"{ArchivePath}: entry not found: {entryPath}");
            using Stream source = entry.Open();
            return ReadCapped(source, _options.MaxEntryBytes, n);
        }

        string file = Path.GetFullPath(Path.Combine(_extractedRoot!, n.Replace('/', Path.DirectorySeparatorChar)));
        EnsureUnderRoot(file, _extractedRoot!);
        if (!File.Exists(file))
            throw new ScsArchiveException($"{ArchivePath}: entry not found: {entryPath}");
        using var fs = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.Read);
        return ReadCapped(fs, _options.MaxEntryBytes, n);
    }

    public string ReadEntryText(string entryPath) => Encoding.UTF8.GetString(ReadEntry(entryPath));

    /// <summary>Extracts every file entry under <paramref name="destinationDirectory"/>
    /// with zip-slip protection. Returns the number of files written.</summary>
    public int ExtractTo(string destinationDirectory)
    {
        ObjectDisposedException.ThrowIf(_disposed, this);
        string root = Path.GetFullPath(destinationDirectory);
        Directory.CreateDirectory(root);
        int written = 0;
        long total = 0;
        foreach (ScsEntry entry in _entries)
        {
            if (entry.IsDirectory) continue;
            byte[] data = ReadEntry(entry.Path);
            total += data.LongLength;
            if (total > _options.MaxTotalBytes)
                throw new ScsArchiveException($"{ArchivePath}: extraction exceeds { _options.MaxTotalBytes} bytes.");
            string target = Path.GetFullPath(Path.Combine(root, entry.Path.Replace('/', Path.DirectorySeparatorChar)));
            EnsureUnderRoot(target, root);
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            File.WriteAllBytes(target, data);
            written++;
        }
        return written;
    }

    private static byte[] ReadCapped(Stream source, long maxBytes, string name)
    {
        using var ms = new MemoryStream();
        byte[] buffer = new byte[81920];
        int read;
        while ((read = source.Read(buffer, 0, buffer.Length)) > 0)
        {
            if (ms.Length + read > maxBytes)
                throw new ScsArchiveException($"Entry '{name}' exceeds the {maxBytes}-byte limit while reading.");
            ms.Write(buffer, 0, read);
        }
        return ms.ToArray();
    }

    // ------------------------------------------------------------ path safety
    public static string NormalizeEntryPath(string path) =>
        path.Replace('\\', '/').TrimStart('/');

    /// <summary>Rejects zip-slip: "..", absolute paths, drive letters, NUL.</summary>
    public static void ValidateEntryPath(string normalizedPath, string archiveForMessage)
    {
        if (normalizedPath.Length == 0 || normalizedPath.Contains('\0')
            || normalizedPath.StartsWith('/') || normalizedPath.Contains(':'))
            throw new ScsArchiveException($"{archiveForMessage}: unsafe entry path '{normalizedPath}'.");
        foreach (string segment in normalizedPath.Split('/'))
            if (segment is ".." or ".")
                throw new ScsArchiveException($"{archiveForMessage}: unsafe entry path '{normalizedPath}' (zip-slip).");
    }

    internal static void EnsureUnderRoot(string fullPath, string root)
    {
        string fullRoot = Path.GetFullPath(root);
        if (!fullRoot.EndsWith(Path.DirectorySeparatorChar)) fullRoot += Path.DirectorySeparatorChar;
        if (!Path.GetFullPath(fullPath).StartsWith(fullRoot, StringComparison.OrdinalIgnoreCase)
            && !string.Equals(Path.GetFullPath(fullPath), fullRoot.TrimEnd(Path.DirectorySeparatorChar), StringComparison.OrdinalIgnoreCase))
            throw new ScsArchiveException($"Path escapes its root: {fullPath}");
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        _zip?.Dispose();
        _zipStream?.Dispose();
    }
}
