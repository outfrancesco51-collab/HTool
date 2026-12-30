// HTool.Scripting — original generic parser/writer for textual SII/def files
// (SiiNunit units, attributes, arrays, tuples, placements, strings, tokens,
// nested blocks, @include). Binary/encrypted SII (ScsC/BSII) is detected and
// refused: no keys, no bypass — open such files in textual form.
using System.Globalization;
using System.Text;

namespace HTool.Scripting;

public sealed class SiiParseException : Exception
{
    public int Line { get; }
    public int Column { get; }
    public SiiParseException(string message, int line = 0, int column = 0)
        : base(line > 0 ? $"{message} (line {line}, column {column})" : message)
    {
        Line = line; Column = column;
    }
}

// ---------------------------------------------------------------- values
public abstract record SiiValue
{
    public abstract string Kind { get; }
    internal abstract void WriteTo(StringBuilder sb);
}

public sealed record SiiString(string Value) : SiiValue
{
    public override string Kind => "string";
    internal override void WriteTo(StringBuilder sb) => SiiWriter.WriteQuoted(sb, Value);
}

/// <summary>Unquoted token such as <c>vehicle.tractor.volvo.fh16</c> or a path.</summary>
public sealed record SiiToken(string Value) : SiiValue
{
    public override string Kind => "token";
    internal override void WriteTo(StringBuilder sb) => sb.Append(Value);
}

public sealed record SiiNumber(double Value, bool IsInteger) : SiiValue
{
    public override string Kind => "number";
    public long AsInt64 => (long)Math.Round(Value);
    internal override void WriteTo(StringBuilder sb) => sb.Append(SiiWriter.FormatNumber(Value, IsInteger));
}

public sealed record SiiBool(bool Value) : SiiValue
{
    public override string Kind => "bool";
    internal override void WriteTo(StringBuilder sb) => sb.Append(Value ? "true" : "false");
}

/// <summary>Parenthesised tuple, e.g. <c>(1, 2.5, 3)</c> or colour <c>(&amp;3f800000, 0, 0)</c>.</summary>
public sealed record SiiTuple(IReadOnlyList<SiiValue> Items) : SiiValue
{
    public override string Kind => "tuple";
    public Vector3D AsVector3D()
    {
        if (Items.Count != 3 || Items.Any(i => i is not SiiNumber))
            throw new InvalidOperationException("Tuple is not a numeric 3-vector.");
        return new Vector3D(((SiiNumber)Items[0]).Value, ((SiiNumber)Items[1]).Value, ((SiiNumber)Items[2]).Value);
    }
    internal override void WriteTo(StringBuilder sb)
    {
        sb.Append('(');
        for (int i = 0; i < Items.Count; i++)
        {
            if (i > 0) sb.Append(", ");
            Items[i].WriteTo(sb);
        }
        sb.Append(')');
    }
}

/// <summary>ETS2 placement: <c>(x, y, z) (qw; qx, qy, qz)</c>.</summary>
public sealed record SiiPlacement(Vector3D Position, Quaternion Rotation) : SiiValue
{
    public override string Kind => "placement";
    public Transform3D ToTransform3D() => new(Position, new Rotation(Rotation), Vector3D.One);
    internal override void WriteTo(StringBuilder sb)
    {
        sb.Append(string.Create(CultureInfo.InvariantCulture,
            $"({SiiWriter.FormatNumber(Position.X, false)}, {SiiWriter.FormatNumber(Position.Y, false)}, {SiiWriter.FormatNumber(Position.Z, false)}) " +
            $"({SiiWriter.FormatNumber(Rotation.W, false)}; {SiiWriter.FormatNumber(Rotation.X, false)}, {SiiWriter.FormatNumber(Rotation.Y, false)}, {SiiWriter.FormatNumber(Rotation.Z, false)})"));
    }
}

/// <summary>Nested anonymous block value: <c>name: { ... }</c>.</summary>
public sealed record SiiBlock(IReadOnlyList<SiiAttribute> Attributes, IReadOnlyList<SiiUnit> Units) : SiiValue
{
    public override string Kind => "block";
    internal override void WriteTo(StringBuilder sb)
    {
        sb.Append("{\n");
        SiiWriter.WriteBody(sb, Attributes, Units, indent: 2);
        sb.Append('}');
    }
}

// ---------------------------------------------------------------- model
public sealed record SiiAttribute(string Name, int? Index, bool IsArray, SiiValue Value)
{
    public override string ToString() =>
        $"{Name}{(IsArray ? $"[{Index?.ToString(CultureInfo.InvariantCulture) ?? ""}]" : "")}: {Value}";
}

public sealed class SiiUnit
{
    public string ClassName { get; }
    /// <summary>Unit name after the colon (may be empty or start with '.').</summary>
    public string Name { get; }
    public List<SiiAttribute> Attributes { get; } = new();
    public List<SiiUnit> Units { get; } = new(); // nested units

    public SiiUnit(string className, string name = "")
    {
        ClassName = className ?? throw new ArgumentNullException(nameof(className));
        Name = name ?? "";
    }

    public IEnumerable<SiiAttribute> Find(string attributeName) =>
        Attributes.Where(a => string.Equals(a.Name, attributeName, StringComparison.OrdinalIgnoreCase));

    public SiiValue? Get(string attributeName) => Find(attributeName).FirstOrDefault()?.Value;

    public string? GetString(string attributeName) => Get(attributeName) switch
    {
        SiiString s => s.Value,
        SiiToken t => t.Value,
        _ => null,
    };

    public double? GetNumber(string attributeName) => Get(attributeName) is SiiNumber n ? n.Value : null;
    public long? GetInt64(string attributeName) => Get(attributeName) is SiiNumber n ? n.AsInt64 : null;
    public bool? GetBool(string attributeName) => Get(attributeName) is SiiBool b ? b.Value : null;

    /// <summary>Array attributes ordered by explicit index, then declaration order for appends.</summary>
    public IReadOnlyList<SiiValue> GetArray(string attributeName)
    {
        var items = Find(attributeName).Select((a, i) => (Attr: a, Order: i)).ToList();
        items.Sort((x, y) =>
        {
            int xi = x.Attr.Index ?? int.MaxValue, yi = y.Attr.Index ?? int.MaxValue;
            return xi != yi ? xi.CompareTo(yi) : x.Order.CompareTo(y.Order);
        });
        return items.Select(i => i.Attr.Value).ToList();
    }

    public IReadOnlyList<string> GetStringArray(string attributeName) =>
        GetArray(attributeName).Select(v => v switch
        {
            SiiString s => s.Value,
            SiiToken t => t.Value,
            _ => v.ToString() ?? "",
        }).ToList();

    public SiiUnit Add(string name, SiiValue value, int? index = null, bool isArray = false)
    {
        Attributes.Add(new SiiAttribute(name, index, isArray, value));
        return this;
    }
}

public sealed class SiiParseOptions
{
    public int MaxTextChars { get; init; } = 64 * 1024 * 1024;
    public int MaxUnits { get; init; } = 200_000;
    public int MaxAttributes { get; init; } = 2_000_000;
    public int MaxDepth { get; init; } = 64;
    public int MaxIncludeDepth { get; init; } = 32;
    /// <summary>Resolves an @include path to its text, or null if unavailable.
    /// When null, includes are recorded in <see cref="SiiDocument.Includes"/> but not expanded.</summary>
    public Func<string, string?>? IncludeResolver { get; init; }
    public bool RequireIncludes { get; init; }
}

public sealed class SiiDocument
{
    public List<SiiUnit> Units { get; } = new();
    public List<string> Includes { get; } = new();
    public string SourceName { get; init; } = "";

    public IEnumerable<SiiUnit> FindByClass(string className) =>
        Units.Where(u => string.Equals(u.ClassName, className, StringComparison.OrdinalIgnoreCase));

    public static SiiDocument Parse(string text, SiiParseOptions? options = null, string sourceName = "")
    {
        ArgumentNullException.ThrowIfNull(text);
        options ??= new SiiParseOptions();
        if (text.Length > options.MaxTextChars)
            throw new SiiParseException($"SII text too large: {text.Length} chars (limit {options.MaxTextChars}).");
        if (LooksBinary(text))
            throw new SiiParseException("Binary/encrypted SII detected (ScsC/BSII): not supported, no bypass. Open the file in textual SII form.");
        var parser = new SiiParser(text, options, sourceName, includeStack: new HashSet<string>(StringComparer.OrdinalIgnoreCase), includeDepth: 0);
        return parser.ParseDocument();
    }

    public static SiiDocument ParseBytes(ReadOnlySpan<byte> bytes, SiiParseOptions? options = null, string sourceName = "")
    {
        if (bytes.Length >= 4)
        {
            string magic = Encoding.ASCII.GetString(bytes[..4]);
            if (magic is "ScsC" or "BSII")
                throw new SiiParseException("Binary/encrypted SII detected (ScsC/BSII): not supported, no bypass. Open the file in textual SII form.");
        }
        // Strip UTF-8 BOM if present.
        if (bytes.Length >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
            bytes = bytes[3..];
        return Parse(Encoding.UTF8.GetString(bytes), options, sourceName);
    }

    public static SiiDocument ParseFile(string path, SiiParseOptions? options = null)
    {
        byte[] bytes = File.ReadAllBytes(path);
        // Default include resolver: relative to the including file's folder.
        if (options?.IncludeResolver is null)
        {
            string dir = Path.GetDirectoryName(Path.GetFullPath(path)) ?? ".";
            var opts = new SiiParseOptions
            {
                MaxTextChars = options?.MaxTextChars ?? 64 * 1024 * 1024,
                MaxUnits = options?.MaxUnits ?? 200_000,
                MaxAttributes = options?.MaxAttributes ?? 2_000_000,
                MaxDepth = options?.MaxDepth ?? 64,
                MaxIncludeDepth = options?.MaxIncludeDepth ?? 32,
                RequireIncludes = options?.RequireIncludes ?? false,
                IncludeResolver = include =>
                {
                    string candidate = Path.GetFullPath(Path.Combine(dir, include.TrimStart('/', '\\')));
                    return File.Exists(candidate) ? File.ReadAllText(candidate) : null;
                },
            };
            return ParseBytes(bytes, opts, path);
        }
        return ParseBytes(bytes, options, path);
    }

    private static bool LooksBinary(string text)
    {
        string head = text.TrimStart('\uFEFF', ' ', '\t', '\r', '\n');
        return head.StartsWith("ScsC", StringComparison.Ordinal) || head.StartsWith("BSII", StringComparison.Ordinal);
    }

    public string ToSii()
    {
        var sb = new StringBuilder();
        sb.Append("SiiNunit\n{\n");
        foreach (string include in Includes)
        {
            sb.Append("@include ");
            SiiWriter.WriteQuoted(sb, include);
            sb.Append('\n');
        }
        foreach (SiiUnit unit in Units)
            SiiWriter.WriteUnit(sb, unit, indent: 0);
        sb.Append("}\n");
        return sb.ToString();
    }
}

internal static class SiiWriter
{
    public static string FormatNumber(double value, bool isInteger)
    {
        if (isInteger && Math.Abs(value - Math.Round(value)) < 1e-9 && Math.Abs(value) < 9e15)
            return ((long)Math.Round(value)).ToString(CultureInfo.InvariantCulture);
        string s = value.ToString("0.###############", CultureInfo.InvariantCulture);
        return s is "-0" ? "0" : s;
    }

    public static void WriteQuoted(StringBuilder sb, string value)
    {
        sb.Append('"');
        foreach (char c in value)
        {
            switch (c)
            {
                case '"': sb.Append("\\\""); break;
                case '\\': sb.Append("\\\\"); break;
                case '\n': sb.Append("\\n"); break;
                case '\r': sb.Append("\\r"); break;
                case '\t': sb.Append("\\t"); break;
                default: sb.Append(c); break;
            }
        }
        sb.Append('"');
    }

    public static void WriteUnit(StringBuilder sb, SiiUnit unit, int indent)
    {
        string pad = new(' ', indent);
        sb.Append(pad).Append(unit.ClassName);
        if (unit.Name.Length > 0) sb.Append(" : ").Append(unit.Name);
        sb.Append("\n").Append(pad).Append("{\n");
        WriteBody(sb, unit.Attributes, unit.Units, indent + 1);
        sb.Append(pad).Append("}\n");
    }

    public static void WriteBody(StringBuilder sb, IReadOnlyList<SiiAttribute> attrs, IReadOnlyList<SiiUnit> units, int indent)
    {
        string pad = new(' ', indent);
        foreach (SiiAttribute a in attrs)
        {
            sb.Append(pad).Append(a.Name);
            if (a.IsArray)
                sb.Append('[').Append(a.Index?.ToString(CultureInfo.InvariantCulture) ?? "").Append(']');
            sb.Append(": ");
            a.Value.WriteTo(sb);
            sb.Append('\n');
        }
        foreach (SiiUnit u in units)
            WriteUnit(sb, u, indent);
    }
}

// ---------------------------------------------------------------- parser
internal sealed class SiiParser
{
    private readonly string _text;
    private readonly SiiParseOptions _options;
    private readonly string _sourceName;
    private readonly HashSet<string> _includeStack;
    private readonly int _includeDepth;
    private int _pos;
    private int _unitCount;
    private int _attrCount;

    public SiiParser(string text, SiiParseOptions options, string sourceName, HashSet<string> includeStack, int includeDepth)
    {
        _text = text; _options = options; _sourceName = sourceName;
        _includeStack = includeStack; _includeDepth = includeDepth;
    }

    private (int Line, int Col) PositionOf(int pos)
    {
        int line = 1, lastNl = -1;
        for (int i = 0; i < pos && i < _text.Length; i++)
            if (_text[i] == '\n') { line++; lastNl = i; }
        return (line, pos - lastNl);
    }

    private SiiParseException Error(string message, int? pos = null)
    {
        var (line, col) = PositionOf(pos ?? _pos);
        return new SiiParseException((_sourceName.Length > 0 ? _sourceName + ": " : "") + message, line, col);
    }

    private bool Eof => _pos >= _text.Length;
    private char Peek => Eof ? '\0' : _text[_pos];

    private void SkipTrivia()
    {
        while (!Eof)
        {
            char c = Peek;
            if (c is ' ' or '\t' or '\r' or '\n' or '\uFEFF') { _pos++; continue; }
            if (c == '#') { while (!Eof && Peek != '\n') _pos++; continue; }
            if (c == '/' && _pos + 1 < _text.Length && _text[_pos + 1] == '/')
            { while (!Eof && Peek != '\n') _pos++; continue; }
            if (c == '/' && _pos + 1 < _text.Length && _text[_pos + 1] == '*')
            {
                int end = _text.IndexOf("*/", _pos + 2, StringComparison.Ordinal);
                if (end < 0) throw Error("Unterminated block comment.");
                _pos = end + 2; continue;
            }
            break;
        }
    }

    private bool TryConsume(char c)
    {
        SkipTrivia();
        if (Peek == c) { _pos++; return true; }
        return false;
    }

    private void Expect(char c)
    {
        if (!TryConsume(c)) throw Error($"Expected '{c}' but found '{(Eof ? "<eof>" : Peek.ToString())}'.");
    }

    private static bool IsTokenChar(char c) =>
        char.IsLetterOrDigit(c) || c is '_' or '.' or '-' or '/' or '$';

    private string ReadToken()
    {
        SkipTrivia();
        int start = _pos;
        // A leading '.' is part of names like ".engine".
        while (!Eof && IsTokenChar(Peek)) _pos++;
        if (_pos == start) throw Error($"Expected a token but found '{(Eof ? "<eof>" : Peek.ToString())}'.");
        return _text[start.._pos];
    }

    private string ReadString()
    {
        SkipTrivia();
        if (Peek != '"') throw Error("Expected a quoted string.");
        _pos++;
        var sb = new StringBuilder();
        while (true)
        {
            if (Eof) throw Error("Unterminated string.");
            char c = _text[_pos++];
            if (c == '"') break;
            if (c == '\\' && !Eof)
            {
                char e = _text[_pos++];
                sb.Append(e switch
                {
                    'n' => '\n', 'r' => '\r', 't' => '\t',
                    '"' => '"', '\\' => '\\', '\'' => '\'',
                    _ => e,
                });
            }
            else sb.Append(c);
        }
        return sb.ToString();
    }

    public SiiDocument ParseDocument()
    {
        var doc = new SiiDocument { SourceName = _sourceName };
        SkipTrivia();
        if (Eof) return doc;

        // Optional SiiNunit { ... } wrapper; bare units (e.g. .mat) also accepted.
        int save = _pos;
        if (char.IsLetter(Peek))
        {
            string first = ReadToken();
            if (first.Equals("SiiNunit", StringComparison.OrdinalIgnoreCase))
            {
                Expect('{');
                ParseBody(doc.Units, doc, depth: 0, topLevel: true);
                Expect('}');
                SkipTrivia();
                if (!Eof) throw Error("Unexpected content after SiiNunit block.");
                return doc;
            }
            _pos = save;
        }
        ParseBody(doc.Units, doc, depth: 0, topLevel: true);
        SkipTrivia();
        if (!Eof) throw Error("Unexpected trailing content.");
        return doc;
    }

    // Parses a sequence of units / includes until '}' or EOF.
    private void ParseBody(List<SiiUnit> units, SiiDocument doc, int depth, bool topLevel)
    {
        while (true)
        {
            SkipTrivia();
            if (Eof) { if (!topLevel) throw Error("Unexpected end of file inside a block."); return; }
            if (Peek == '}') return;
            if (Peek == '@') { ParseInclude(doc); continue; }
            units.Add(ParseUnit(doc, depth));
        }
    }

    private void ParseInclude(SiiDocument doc)
    {
        int start = _pos;
        _pos++; // '@'
        string directive = ReadToken();
        if (!directive.Equals("include", StringComparison.OrdinalIgnoreCase))
            throw Error($"Unknown directive '@{directive}'.", start);
        string path = ReadString();
        doc.Includes.Add(path);

        if (_options.IncludeResolver is null)
        {
            if (_options.RequireIncludes)
                throw Error($"@include \"{path}\" cannot be resolved (no include resolver configured).", start);
            return;
        }
        if (_includeDepth >= _options.MaxIncludeDepth)
            throw Error($"@include depth limit ({_options.MaxIncludeDepth}) exceeded at \"{path}\".", start);
        if (!_includeStack.Add(path))
            throw Error($"@include cycle detected at \"{path}\".", start);
        try
        {
            string? included = _options.IncludeResolver(path);
            if (included is null)
            {
                if (_options.RequireIncludes) throw Error($"@include \"{path}\" not found.", start);
                return;
            }
            var sub = new SiiParser(included, _options, path, _includeStack, _includeDepth + 1);
            SiiDocument subDoc = sub.ParseDocument();
            doc.Units.AddRange(subDoc.Units);
            foreach (string nested in subDoc.Includes)
                if (!doc.Includes.Contains(nested)) doc.Includes.Add(nested);
        }
        finally { _includeStack.Remove(path); }
    }

    private SiiUnit ParseUnit(SiiDocument doc, int depth)
    {
        if (depth > _options.MaxDepth) throw Error($"Nesting depth limit ({_options.MaxDepth}) exceeded.");
        if (++_unitCount > _options.MaxUnits) throw Error($"Unit count limit ({_options.MaxUnits}) exceeded.");
        string className = ReadToken();
        string name = "";
        SkipTrivia();
        if (Peek == ':')
        {
            _pos++;
            SkipTrivia();
            name = Peek == '"' ? ReadString() : ReadToken();
        }
        Expect('{');
        var unit = new SiiUnit(className, name);
        ParseUnitBody(unit, doc, depth + 1);
        Expect('}');
        return unit;
    }

    private void ParseUnitBody(SiiUnit unit, SiiDocument doc, int depth)
    {
        while (true)
        {
            SkipTrivia();
            if (Eof) throw Error($"Unexpected end of file inside unit '{unit.ClassName}'.");
            if (Peek == '}') return;
            if (Peek == '@') { ParseInclude(doc); continue; }

            int save = _pos;
            string ident = ReadToken();
            SkipTrivia();

            // Nested unit:  ident : name { ... }   or   ident { ... }
            // Attribute:    ident [i] : value      or   ident : value
            if (Peek == '{')
            {
                _pos = save;
                unit.Units.Add(ParseUnit(doc, depth));
                continue;
            }
            if (Peek == ':')
            {
                int afterColon = _pos + 1;
                // Look ahead: token/string followed by '{' means nested unit,
                // unless the value itself starts a block (handled as attribute).
                int probe = afterColon;
                while (probe < _text.Length && char.IsWhiteSpace(_text[probe])) probe++;
                if (probe < _text.Length && _text[probe] != '{' && _text[probe] != '(' && _text[probe] != '"')
                {
                    int p2 = probe;
                    while (p2 < _text.Length && IsTokenChar(_text[p2])) p2++;
                    int p3 = p2;
                    while (p3 < _text.Length && char.IsWhiteSpace(_text[p3])) p3++;
                    if (p3 < _text.Length && _text[p3] == '{')
                    {
                        _pos = save;
                        unit.Units.Add(ParseUnit(doc, depth));
                        continue;
                    }
                }
                else if (probe < _text.Length && _text[probe] == '"')
                {
                    // material : "eut2.x" { ... } nested form
                    int p2 = probe + 1;
                    while (p2 < _text.Length && _text[p2] != '"') { if (_text[p2] == '\\') p2++; p2++; }
                    int p3 = p2 + 1;
                    while (p3 < _text.Length && char.IsWhiteSpace(_text[p3])) p3++;
                    if (p3 < _text.Length && _text[p3] == '{')
                    {
                        _pos = save;
                        unit.Units.Add(ParseUnit(doc, depth));
                        continue;
                    }
                }
            }

            // Attribute.
            bool isArray = false;
            int? index = null;
            if (Peek == '[')
            {
                isArray = true;
                _pos++;
                SkipTrivia();
                if (Peek != ']')
                {
                    string num = ReadToken();
                    if (!int.TryParse(num, NumberStyles.Integer, CultureInfo.InvariantCulture, out int idx) || idx < 0)
                        throw Error($"Invalid array index '[{num}]'.");
                    index = idx;
                }
                Expect(']');
            }
            Expect(':');
            if (++_attrCount > _options.MaxAttributes) throw Error($"Attribute count limit ({_options.MaxAttributes}) exceeded.");
            SiiValue value = ParseValue(doc, depth);
            unit.Attributes.Add(new SiiAttribute(ident, index, isArray, value));
        }
    }

    private SiiValue ParseValue(SiiDocument doc, int depth)
    {
        if (depth > _options.MaxDepth) throw Error($"Nesting depth limit ({_options.MaxDepth}) exceeded.");
        SkipTrivia();
        if (Eof) throw Error("Expected a value but reached end of file.");
        char c = Peek;

        if (c == '"') return new SiiString(ReadString());
        if (c == '{')
        {
            _pos++;
            var holder = new SiiUnit("");
            ParseUnitBody(holder, doc, depth + 1);
            Expect('}');
            return new SiiBlock(holder.Attributes, holder.Units);
        }
        if (c == '(')
        {
            SiiTuple first = ParseTuple(doc, depth);
            SkipTrivia();
            if (Peek == '(')
            {
                // Placement: (x,y,z) (qw; qx,qy,qz)
                SiiTuple second = ParseTuple(doc, depth);
                if (first.Items.Count == 3 && second.Items.Count == 4
                    && first.Items.All(i => i is SiiNumber) && second.Items.All(i => i is SiiNumber))
                {
                    Vector3D pos = first.AsVector3D();
                    var n = second.Items.Cast<SiiNumber>().Select(x => x.Value).ToArray();
                    return new SiiPlacement(pos, new Quaternion(n[0], n[1], n[2], n[3]).Normalized);
                }
                throw Error("Invalid placement value: expected (x, y, z) (qw; qx, qy, qz).");
            }
            return first;
        }
        if (c == '&')
        {
            // ETS2 hex-encoded float: &3f800000 == 1.0f
            _pos++;
            int start = _pos;
            while (!Eof && Uri.IsHexDigit(Peek)) _pos++;
            string hex = _text[start.._pos];
            if (hex.Length == 0 || hex.Length > 8
                || !uint.TryParse(hex, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out uint bits))
                throw Error($"Invalid hex float '&{hex}'.");
            return new SiiNumber(BitConverter.UInt32BitsToSingle(bits), IsInteger: false);
        }
        if (char.IsDigit(c) || ((c == '-' || c == '+') && _pos + 1 < _text.Length
                && (char.IsDigit(_text[_pos + 1]) || _text[_pos + 1] == '.')))
        {
            return ParseNumber();
        }

        string token = ReadToken();
        if (token.Equals("true", StringComparison.OrdinalIgnoreCase)) return new SiiBool(true);
        if (token.Equals("false", StringComparison.OrdinalIgnoreCase)) return new SiiBool(false);
        if (token.Equals("null", StringComparison.OrdinalIgnoreCase)) return new SiiToken(token);
        return new SiiToken(token);
    }

    private SiiTuple ParseTuple(SiiDocument doc, int depth)
    {
        Expect('(');
        var items = new List<SiiValue>();
        while (true)
        {
            SkipTrivia();
            if (Peek == ')') { _pos++; break; }
            items.Add(ParseValue(doc, depth + 1));
            SkipTrivia();
            if (Peek is ',' or ';') { _pos++; continue; }
            if (Peek == ')') { _pos++; break; }
            throw Error($"Expected ',' or ')' in tuple but found '{Peek}'.");
        }
        return new SiiTuple(items);
    }

    private SiiNumber ParseNumber()
    {
        int start = _pos;
        if (Peek is '-' or '+') _pos++;
        bool isFloat = false;
        while (!Eof && char.IsDigit(Peek)) _pos++;
        if (!Eof && Peek == '.' && _pos + 1 < _text.Length && char.IsDigit(_text[_pos + 1]))
        {
            isFloat = true;
            _pos++;
            while (!Eof && char.IsDigit(Peek)) _pos++;
        }
        if (!Eof && (Peek is 'e' or 'E'))
        {
            int save = _pos;
            _pos++;
            if (!Eof && Peek is '-' or '+') _pos++;
            if (!Eof && char.IsDigit(Peek))
            {
                isFloat = true;
                while (!Eof && char.IsDigit(Peek)) _pos++;
            }
            else _pos = save;
        }
        string raw = _text[start.._pos];
        if (!double.TryParse(raw, NumberStyles.Float, CultureInfo.InvariantCulture, out double value))
            throw Error($"Invalid number '{raw}'.", start);
        return new SiiNumber(value, IsInteger: !isFloat);
    }
}
