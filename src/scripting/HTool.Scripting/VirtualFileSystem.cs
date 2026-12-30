// HTool.Scripting — overlay virtual file system over folders and .scs archives.
// Later mounts win (ETS2 mod load order: higher priority overrides base game).
using System.Text;

namespace HTool.Scripting;

public sealed record VfsEntry(string Path, long Size, string Source);

public sealed class VirtualFileSystem
{
    private interface IMount
    {
        string Source { get; }
        IEnumerable<VfsEntry> List();
        bool Contains(string normalizedPath);
        bool TryRead(string normalizedPath, out byte[] data);
    }

    private sealed class DirectoryMount : IMount
    {
        private readonly string _root;
        private readonly Dictionary<string, string> _files = new(StringComparer.OrdinalIgnoreCase);
        public string Source { get; }

        public DirectoryMount(string root, int maxFiles)
        {
            _root = Path.GetFullPath(root);
            if (!Directory.Exists(_root))
                throw new DirectoryNotFoundException($"VFS mount folder not found: {root}");
            Source = "dir:" + _root;
            foreach (string file in Directory.EnumerateFiles(_root, "*", SearchOption.AllDirectories))
            {
                string rel = ScsArchive.NormalizeEntryPath(Path.GetRelativePath(_root, file));
                try { ScsArchive.ValidateEntryPath(rel, _root); }
                catch (ScsArchiveException) { continue; } // skip unsafe names in a user folder
                _files[rel] = file;
                if (_files.Count > maxFiles)
                    throw new InvalidOperationException($"VFS mount '{root}' exceeds {maxFiles} files.");
            }
        }

        public IEnumerable<VfsEntry> List() =>
            _files.Select(kv => new VfsEntry(kv.Key, new FileInfo(kv.Value).Length, Source));
        public bool Contains(string normalizedPath) => _files.ContainsKey(normalizedPath);

        public bool TryRead(string normalizedPath, out byte[] data)
        {
            if (_files.TryGetValue(normalizedPath, out string? file))
            {
                data = File.ReadAllBytes(file);
                return true;
            }
            data = Array.Empty<byte>();
            return false;
        }
    }

    private sealed class ArchiveMount : IMount
    {
        private readonly ScsArchive _archive;
        public string Source { get; }
        public ArchiveMount(ScsArchive archive)
        {
            _archive = archive;
            Source = $"scs:{archive.ArchivePath} ({archive.Kind})";
        }
        public IEnumerable<VfsEntry> List() =>
            _archive.Entries.Where(e => !e.IsDirectory).Select(e => new VfsEntry(e.Path, e.Size, Source));
        public bool Contains(string normalizedPath) => _archive.Contains(normalizedPath);
        public bool TryRead(string normalizedPath, out byte[] data)
        {
            if (_archive.Contains(normalizedPath))
            {
                data = _archive.ReadEntry(normalizedPath);
                return true;
            }
            data = Array.Empty<byte>();
            return false;
        }
    }

    private readonly List<IMount> _mounts = new(); // later = higher priority
    private readonly int _maxFilesPerMount;

    public VirtualFileSystem(int maxFilesPerMount = 500_000) => _maxFilesPerMount = maxFilesPerMount;

    public VirtualFileSystem MountDirectory(string root)
    {
        _mounts.Add(new DirectoryMount(root, _maxFilesPerMount));
        return this;
    }

    /// <summary>Mounts an already-open archive. The caller keeps ownership/disposal.</summary>
    public VirtualFileSystem MountArchive(ScsArchive archive)
    {
        ArgumentNullException.ThrowIfNull(archive);
        _mounts.Add(new ArchiveMount(archive));
        return this;
    }

    public VirtualFileSystem MountScs(string archivePath, ScsArchiveOptions? options = null) =>
        MountArchive(ScsArchive.Open(archivePath, options));

    private static string Normalize(string path)
    {
        string n = ScsArchive.NormalizeEntryPath(path).TrimEnd('/');
        ScsArchive.ValidateEntryPath(n, "VFS");
        return n;
    }

    public bool Exists(string path)
    {
        string n = Normalize(path);
        for (int i = _mounts.Count - 1; i >= 0; i--)
            if (_mounts[i].Contains(n)) return true;
        return false;
    }

    public byte[] ReadBytes(string path)
    {
        string n = Normalize(path);
        for (int i = _mounts.Count - 1; i >= 0; i--)
            if (_mounts[i].TryRead(n, out byte[] data)) return data;
        throw new FileNotFoundException($"VFS file not found: {path} (mounts: {_mounts.Count})", path);
    }

    public bool TryReadBytes(string path, out byte[] data)
    {
        string n = Normalize(path);
        for (int i = _mounts.Count - 1; i >= 0; i--)
            if (_mounts[i].TryRead(n, out data)) return true;
        data = Array.Empty<byte>();
        return false;
    }

    public string ReadText(string path) => Encoding.UTF8.GetString(ReadBytes(path));

    /// <summary>Parses a textual SII/def file from the VFS, resolving @include inside the VFS.</summary>
    public SiiDocument ReadSii(string path, SiiParseOptions? options = null)
    {
        byte[] bytes = ReadBytes(path);
        var opts = new SiiParseOptions
        {
            MaxTextChars = options?.MaxTextChars ?? 64 * 1024 * 1024,
            MaxUnits = options?.MaxUnits ?? 200_000,
            MaxAttributes = options?.MaxAttributes ?? 2_000_000,
            MaxDepth = options?.MaxDepth ?? 64,
            MaxIncludeDepth = options?.MaxIncludeDepth ?? 32,
            RequireIncludes = options?.RequireIncludes ?? false,
            IncludeResolver = options?.IncludeResolver ?? (include =>
                TryReadBytes(include.TrimStart('/'), out byte[] b) ? Encoding.UTF8.GetString(b) : null),
        };
        return SiiDocument.ParseBytes(bytes, opts, path);
    }

    /// <summary>All visible files (overlay resolved), optionally under a prefix folder.</summary>
    public IReadOnlyList<VfsEntry> List(string prefix = "")
    {
        string p = prefix.Length == 0 ? "" : ScsArchive.NormalizeEntryPath(prefix).TrimEnd('/') + "/";
        var visible = new Dictionary<string, VfsEntry>(StringComparer.OrdinalIgnoreCase);
        foreach (IMount mount in _mounts) // low to high priority: later overwrites
            foreach (VfsEntry entry in mount.List())
                if (p.Length == 0 || entry.Path.StartsWith(p, StringComparison.OrdinalIgnoreCase))
                    visible[entry.Path] = entry;
        return visible.Values.OrderBy(e => e.Path, StringComparer.OrdinalIgnoreCase).ToList();
    }

    /// <summary>Searches visible paths. Pattern supports '*' and '?' wildcards;
    /// without wildcards it is a case-insensitive substring match.</summary>
    public IReadOnlyList<VfsEntry> Search(string pattern)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(pattern);
        bool wildcard = pattern.Contains('*') || pattern.Contains('?');
        return List().Where(e => wildcard
            ? WildcardMatch(pattern, e.Path)
            : e.Path.Contains(pattern, StringComparison.OrdinalIgnoreCase)).ToList();
    }

    internal static bool WildcardMatch(string pattern, string value)
    {
        // Iterative glob match, case-insensitive, '*' spans '/' too (path search).
        int p = 0, v = 0, starP = -1, starV = 0;
        while (v < value.Length)
        {
            if (p < pattern.Length && (pattern[p] == '?'
                    || char.ToUpperInvariant(pattern[p]) == char.ToUpperInvariant(value[v])))
            { p++; v++; }
            else if (p < pattern.Length && pattern[p] == '*')
            { starP = p++; starV = v; }
            else if (starP >= 0)
            { p = starP + 1; v = ++starV; }
            else return false;
        }
        while (p < pattern.Length && pattern[p] == '*') p++;
        return p == pattern.Length;
    }
}

