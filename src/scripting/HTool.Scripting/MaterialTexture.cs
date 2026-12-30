// HTool.Scripting — ETS2 material (.mat), texture object (.tobj) and DDS header.
// .mat is SII-like text; textual .tobj is parsed properly, binary .tobj only
// via a declared low-confidence string scan (same honesty rule as FORMATS.md).
using System.Buffers.Binary;
using System.Text;

namespace HTool.Scripting;

public sealed record MaterialTextureSlot(int Index, string? TexturePath, string? TextureName);

public sealed class Material
{
    public string Effect { get; init; } = "";
    public IReadOnlyList<MaterialTextureSlot> Textures { get; init; } = Array.Empty<MaterialTextureSlot>();
    public SiiUnit Unit { get; init; } = new("material");

    public static Material Parse(string text)
    {
        SiiDocument doc = SiiDocument.Parse(text);
        SiiUnit unit = doc.Units.FirstOrDefault(u =>
                u.ClassName.Equals("material", StringComparison.OrdinalIgnoreCase))
            ?? throw new FormatException("No 'material' unit found in .mat text.");

        var paths = unit.Find("texture").ToDictionary(a => a.Index ?? 0,
            a => a.Value is SiiString s ? s.Value : a.Value is SiiToken t ? t.Value : null);
        var names = unit.Find("texture_name").ToDictionary(a => a.Index ?? 0,
            a => a.Value is SiiString s ? s.Value : a.Value is SiiToken t ? t.Value : null);
        var slots = paths.Keys.Union(names.Keys).OrderBy(i => i)
            .Select(i => new MaterialTextureSlot(i,
                paths.TryGetValue(i, out string? p) ? p : null,
                names.TryGetValue(i, out string? n) ? n : null))
            .ToList();

        return new Material { Effect = unit.Name, Textures = slots, Unit = unit };
    }

    public static Material ParseFile(string path) => Parse(File.ReadAllText(path));
}

public sealed class Tobj
{
    public string? MapType { get; init; }          // e.g. "2d", "cube"
    public string? TexturePath { get; init; }      // e.g. /vehicle/.../x.dds
    public IReadOnlyList<string> AddressModes { get; init; } = Array.Empty<string>();
    public bool IsBinary { get; init; }
    /// <summary>"high" for textual tobj, "low" for the binary string-scan heuristic.</summary>
    public string Confidence { get; init; } = "high";

    public static Tobj Parse(ReadOnlySpan<byte> data)
    {
        // Textual tobj is plain ASCII-ish text starting with "map".
        string head = Encoding.ASCII.GetString(data[..Math.Min(data.Length, 64)]);
        bool looksText = head.TrimStart().StartsWith("map", StringComparison.OrdinalIgnoreCase)
            && data.ToArray().All(b => b is >= 0x09 and < 0x7F || b >= 0x80);
        if (looksText)
            return ParseText(Encoding.UTF8.GetString(data));
        return ParseBinaryHeuristic(data);
    }

    public static Tobj ParseText(string text)
    {
        string? mapType = null;
        string? texturePath = null;
        var addr = new List<string>();
        bool inAddr = false;

        foreach (string rawLine in text.Split('\n'))
        {
            string line = rawLine.Trim();
            if (line.Length == 0 || line.StartsWith('#')) continue;
            string[] parts = line.Split(new[] { ' ', '\t' }, StringSplitOptions.RemoveEmptyEntries);
            if (parts[0].Equals("map", StringComparison.OrdinalIgnoreCase))
            {
                if (parts.Length > 1) mapType = parts[1];
                inAddr = false;
                continue;
            }
            if (parts[0].Equals("addr", StringComparison.OrdinalIgnoreCase))
            {
                inAddr = true;
                addr.AddRange(parts.Skip(1));
                continue;
            }
            if (line.Contains(".dds", StringComparison.OrdinalIgnoreCase)
                || line.Contains(".tga", StringComparison.OrdinalIgnoreCase))
            {
                texturePath = parts[0];
                inAddr = false;
                continue;
            }
            if (inAddr) addr.Add(parts[0]);
        }

        return new Tobj
        {
            MapType = mapType,
            TexturePath = texturePath,
            AddressModes = addr,
            IsBinary = false,
            Confidence = "high",
        };
    }

    private static Tobj ParseBinaryHeuristic(ReadOnlySpan<byte> data)
    {
        // Declared heuristic: scan printable ASCII runs for a .dds path.
        string? found = null;
        var run = new StringBuilder();
        for (int i = 0; i <= data.Length; i++)
        {
            byte b = i < data.Length ? data[i] : (byte)0;
            if (b is >= 0x20 and < 0x7F) run.Append((char)b);
            else
            {
                string s = run.ToString();
                run.Clear();
                int idx = s.IndexOf(".dds", StringComparison.OrdinalIgnoreCase);
                if (idx > 0)
                {
                    // Walk back over path characters to the start of the path.
                    int start = idx;
                    while (start > 0 && (char.IsLetterOrDigit(s[start - 1])
                           || s[start - 1] is '/' or '_' or '-' or '.'))
                        start--;
                    found = s[start..(idx + 4)];
                    break;
                }
            }
        }
        return new Tobj
        {
            MapType = null,
            TexturePath = found,
            AddressModes = Array.Empty<string>(),
            IsBinary = true,
            Confidence = "low",
        };
    }

    public static Tobj ParseFile(string path) => Parse(File.ReadAllBytes(path));
}

public sealed class DdsHeader
{
    public int Width { get; init; }
    public int Height { get; init; }
    public int MipMapCount { get; init; }
    public string FourCc { get; init; } = "";
    public uint? DxgiFormat { get; init; }
    /// <summary>BC1..BC7 / DXTn / uncompressed description, when recognised.</summary>
    public string FormatName { get; init; } = "unknown";
    public int HeaderBytes { get; init; } = 128;

    private static readonly Dictionary<uint, string> DxgiNames = new()
    {
        [71] = "BC1_UNORM", [72] = "BC1_UNORM_SRGB",
        [74] = "BC2_UNORM", [75] = "BC2_UNORM_SRGB",
        [77] = "BC3_UNORM", [78] = "BC3_UNORM_SRGB",
        [80] = "BC4_UNORM", [83] = "BC5_UNORM",
        [95] = "BC6H_UF16", [96] = "BC6H_SF16",
        [98] = "BC7_UNORM", [99] = "BC7_UNORM_SRGB",
        [28] = "R8G8B8A8_UNORM", [29] = "R8G8B8A8_UNORM_SRGB",
        [61] = "R8_UNORM",
    };

    public static DdsHeader Parse(ReadOnlySpan<byte> data)
    {
        if (data.Length < 128)
            throw new FormatException($"DDS file too small for a header ({data.Length} bytes).");
        if (!(data[0] == (byte)'D' && data[1] == (byte)'D' && data[2] == (byte)'S' && data[3] == (byte)' '))
            throw new FormatException("Missing DDS magic.");
        uint headerSize = BinaryPrimitives.ReadUInt32LittleEndian(data[4..]);
        if (headerSize != 124)
            throw new FormatException($"Unexpected DDS header size {headerSize} (expected 124).");

        int height = (int)BinaryPrimitives.ReadUInt32LittleEndian(data[12..]);
        int width = (int)BinaryPrimitives.ReadUInt32LittleEndian(data[16..]);
        int mips = (int)BinaryPrimitives.ReadUInt32LittleEndian(data[28..]);
        // DDS_PIXELFORMAT at offset 76: size(4) flags(4) fourcc(4) ...
        string fourCc = Encoding.ASCII.GetString(data.Slice(84, 4)).TrimEnd('\0');
        uint pfFlags = BinaryPrimitives.ReadUInt32LittleEndian(data[80..]);

        uint? dxgi = null;
        int headerBytes = 128;
        string format;
        if (fourCc == "DX10")
        {
            if (data.Length < 148)
                throw new FormatException("DX10 DDS header truncated (needs 148 bytes).");
            dxgi = BinaryPrimitives.ReadUInt32LittleEndian(data[128..]);
            headerBytes = 148;
            format = DxgiNames.TryGetValue(dxgi.Value, out string? name) ? name : $"DXGI_{dxgi.Value}";
        }
        else if (fourCc.Length > 0)
        {
            format = fourCc switch
            {
                "DXT1" => "BC1 (DXT1)",
                "DXT3" => "BC2 (DXT3)",
                "DXT5" => "BC3 (DXT5)",
                "ATI1" => "BC4 (ATI1)",
                "ATI2" => "BC5 (ATI2)",
                _ => fourCc,
            };
        }
        else
        {
            uint rgbBitCount = BinaryPrimitives.ReadUInt32LittleEndian(data[88..]);
            format = (pfFlags & 0x40) != 0 ? $"uncompressed {rgbBitCount}bpp" : "unknown";
        }

        return new DdsHeader
        {
            Width = width,
            Height = height,
            MipMapCount = Math.Max(mips, 1),
            FourCc = fourCc,
            DxgiFormat = dxgi,
            FormatName = format,
            HeaderBytes = headerBytes,
        };
    }

    /// <summary>Dimensions of each mip level, level 0 first.</summary>
    public IReadOnlyList<(int Width, int Height)> MipLevels()
    {
        var levels = new List<(int, int)>();
        int w = Width, h = Height;
        for (int i = 0; i < MipMapCount; i++)
        {
            levels.Add((Math.Max(w, 1), Math.Max(h, 1)));
            w = Math.Max(w / 2, 1);
            h = Math.Max(h / 2, 1);
        }
        return levels;
    }

    /// <summary>Estimated payload bytes for BC formats (8 or 16 B per 4x4 block);
    /// null when the format's block size is not known here.</summary>
    public long? EstimatePayloadBytes()
    {
        int? blockBytes = FormatName switch
        {
            string f when f.StartsWith("BC1") || f.StartsWith("BC4") => 8,
            string f when f.StartsWith("BC2") || f.StartsWith("BC3") || f.StartsWith("BC5")
                || f.StartsWith("BC6") || f.StartsWith("BC7") => 16,
            _ => null,
        };
        if (blockBytes is null) return null;
        long total = 0;
        foreach ((int w, int h) in MipLevels())
            total += (long)Math.Max(1, (w + 3) / 4) * Math.Max(1, (h + 3) / 4) * blockBytes.Value;
        return total;
    }

    public static DdsHeader ParseFile(string path)
    {
        using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        byte[] head = new byte[148];
        int read = fs.Read(head, 0, head.Length);
        return Parse(head.AsSpan(0, read));
    }
}
