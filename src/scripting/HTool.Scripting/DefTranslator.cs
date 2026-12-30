// HTool.Scripting — translates ETS2 SII/def units into typed DTO objects.
// Known classes (vehicle, accessory, cargo, city, prefab, model, mod manifest)
// get typed convenience fields; every attribute is also kept generically and
// unknown attributes/classes are preserved verbatim, so
// SII -> JSON -> SII round-trips without losing data.
using System.Globalization;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace HTool.Scripting;

public abstract class DefObject
{
    public string ClassName { get; init; } = "";
    public string UnitName { get; init; } = "";
    /// <summary>All attributes, in declaration order (source of truth for round-trip).</summary>
    public List<SiiAttribute> Attributes { get; init; } = new();
    /// <summary>Attributes not in the known set for this class, preserved as-is.</summary>
    public List<SiiAttribute> UnknownAttributes { get; init; } = new();
    /// <summary>Generic CLR view: string / double / bool / List / Dictionary / placement map.</summary>
    public Dictionary<string, object?> Properties { get; init; } = new(StringComparer.OrdinalIgnoreCase);

    public string? GetString(string name) => Properties.TryGetValue(name, out object? v) ? v as string : null;
    public double? GetNumber(string name) => Properties.TryGetValue(name, out object? v) && v is double d ? d : null;
    public long? GetInt64(string name) => GetNumber(name) is double d ? (long)Math.Round(d) : null;
    public bool? GetBool(string name) => Properties.TryGetValue(name, out object? v) && v is bool b ? b : null;
    public IReadOnlyList<string> GetStringList(string name) =>
        Properties.TryGetValue(name, out object? v) && v is List<object?> list
            ? list.Select(x => x?.ToString() ?? "").ToList()
            : Array.Empty<string>();

    public SiiUnit ToSiiUnit()
    {
        var unit = new SiiUnit(ClassName, UnitName);
        unit.Attributes.AddRange(Attributes);
        return unit;
    }
}

public sealed class VehicleDef : DefObject
{
    public string? DataPath => GetString("data_path");
    public IReadOnlyList<string> Accessories => GetStringList("accessories");
    public IReadOnlyList<string> SuitableFor => GetStringList("suitable_for");
    /// <summary>Brand segment of vehicle.tractor.&lt;brand&gt;.&lt;model&gt;, when present.</summary>
    public string? Brand => UnitName.Split('.') is { Length: >= 4 } parts ? parts[2] : null;
    public string? Model => UnitName.Split('.') is { Length: >= 4 } parts ? string.Join(".", parts[3..]) : null;
}

public sealed class AccessoryDef : DefObject
{
    public string? DataPath => GetString("data_path");
    public long? Price => GetInt64("price");
    public long? Unlock => GetInt64("unlock");
    public string? Icon => GetString("icon");
    public string? Variant => GetString("variant");
    public string? Look => GetString("look");
    public IReadOnlyList<string> SuitableFor => GetStringList("suitable_for");
    public IReadOnlyList<string> Defaults => GetStringList("defaults");
}

public sealed class CargoDef : DefObject
{
    public string? Name => GetString("name");
    public double? Mass => GetNumber("mass");
    public double? Volume => GetNumber("volume");
    public bool? Fragile => GetBool("fragile");
    public bool? Valuable => GetBool("valuable");
    public IReadOnlyList<string> BodyTypes => GetStringList("body_types");
    public IReadOnlyList<string> Groups => GetStringList("group");
}

public sealed class CityDef : DefObject
{
    public string? CityName => GetString("city_name");
    public string? Country => GetString("country");
    public long? Population => GetInt64("population");
    public double? MapX => GetNumber("map_x");
    public double? MapY => GetNumber("map_y");
}

public sealed class PrefabDef : DefObject
{
    public string? PrefabDesc => GetString("prefab_desc") ?? GetString("model_desc");
    public string? Category => GetString("category");
    public string? Token => GetString("token");
}

public sealed class ModelDef : DefObject
{
    public string? ModelDesc => GetString("model_desc") ?? GetString("model");
    public string? Category => GetString("category");
    public IReadOnlyList<object?> LodDist =>
        Properties.TryGetValue("lod_dist", out object? v) && v is List<object?> list ? list : Array.Empty<object?>();
}

public sealed class ModManifestDef : DefObject
{
    public string? DisplayName => GetString("display_name");
    public string? Author => GetString("author");
    public string? PackageVersion => GetString("package_version");
    public string? Description => GetString("description");
    public string? Icon => GetString("icon");
    public IReadOnlyList<string> Categories => GetStringList("category");
}

public sealed class UnknownDef : DefObject { }

public static class DefTranslator
{
    private static readonly Dictionary<string, HashSet<string>> KnownAttributes = new(StringComparer.OrdinalIgnoreCase)
    {
        ["vehicle"] = new(StringComparer.OrdinalIgnoreCase) { "data_path", "accessories", "suitable_for" },
        ["accessory"] = new(StringComparer.OrdinalIgnoreCase)
            { "data_path", "price", "unlock", "icon", "variant", "look", "suitable_for", "defaults", "name", "info", "extra_info" },
        ["cargo"] = new(StringComparer.OrdinalIgnoreCase)
            { "name", "mass", "volume", "fragile", "valuable", "body_types", "group", "unit_reward_per_km", "unit_load_time" },
        ["city"] = new(StringComparer.OrdinalIgnoreCase) { "city_name", "country", "population", "map_x", "map_y" },
        ["prefab"] = new(StringComparer.OrdinalIgnoreCase) { "prefab_desc", "model_desc", "category", "token" },
        ["model"] = new(StringComparer.OrdinalIgnoreCase) { "model_desc", "model", "category", "lod_dist" },
        ["manifest"] = new(StringComparer.OrdinalIgnoreCase)
            { "display_name", "author", "package_version", "description", "icon", "category", "compatible_versions", "dlc_dependencies" },
    };

    /// <summary>Classifies an SII class name into a translator category key.</summary>
    public static string CategoryOf(string className)
    {
        string c = className.ToLowerInvariant();
        if (c == "mod_package") return "manifest";
        if (c.Contains("accessory")) return "accessory";
        if (c == "vehicle" || c.StartsWith("vehicle_") || c.Contains("tractor")) return "vehicle";
        if (c.Contains("cargo")) return "cargo";
        if (c.Contains("city")) return "city";
        if (c.Contains("prefab")) return "prefab";
        if (c.Contains("model")) return "model";
        return "unknown";
    }

    public static IReadOnlyList<DefObject> Translate(SiiDocument document)
    {
        ArgumentNullException.ThrowIfNull(document);
        return document.Units.Select(TranslateUnit).ToList();
    }

    public static DefObject TranslateUnit(SiiUnit unit)
    {
        ArgumentNullException.ThrowIfNull(unit);
        string category = CategoryOf(unit.ClassName);
        var properties = new Dictionary<string, object?>(StringComparer.OrdinalIgnoreCase);
        foreach (IGrouping<string, SiiAttribute> group in unit.Attributes.GroupBy(a => a.Name, StringComparer.OrdinalIgnoreCase))
        {
            var items = group.ToList();
            if (items.Count == 1 && !items[0].IsArray)
                properties[group.Key] = ValueToClr(items[0].Value);
            else
            {
                // Array (or repeated) attribute: order by index, appends last.
                var ordered = items.Select((a, i) => (Attr: a, Order: i))
                    .OrderBy(x => x.Attr.Index ?? int.MaxValue).ThenBy(x => x.Order)
                    .Select(x => ValueToClr(x.Attr.Value)).ToList();
                properties[group.Key] = ordered;
            }
        }

        HashSet<string>? known = KnownAttributes.TryGetValue(category, out HashSet<string>? k) ? k : null;
        var unknown = unit.Attributes
            .Where(a => known is null || !known.Contains(a.Name))
            .ToList();

        DefObject result = category switch
        {
            "vehicle" => new VehicleDef(),
            "accessory" => new AccessoryDef(),
            "cargo" => new CargoDef(),
            "city" => new CityDef(),
            "prefab" => new PrefabDef(),
            "model" => new ModelDef(),
            "manifest" => new ModManifestDef(),
            _ => new UnknownDef(),
        };
        // init-only properties are set through a helper to keep the DTOs immutable-ish.
        return Populate(result, unit.ClassName, unit.Name, unit.Attributes.ToList(), unknown, properties);
    }

    private static DefObject Populate(DefObject target, string className, string unitName,
        List<SiiAttribute> attributes, List<SiiAttribute> unknown, Dictionary<string, object?> properties)
    {
        // DefObject uses init accessors; construct via reflection-free object
        // initialiser is impossible on an existing instance, so rebuild typed.
        return target switch
        {
            VehicleDef => new VehicleDef { ClassName = className, UnitName = unitName, Attributes = attributes, UnknownAttributes = unknown, Properties = properties },
            AccessoryDef => new AccessoryDef { ClassName = className, UnitName = unitName, Attributes = attributes, UnknownAttributes = unknown, Properties = properties },
            CargoDef => new CargoDef { ClassName = className, UnitName = unitName, Attributes = attributes, UnknownAttributes = unknown, Properties = properties },
            CityDef => new CityDef { ClassName = className, UnitName = unitName, Attributes = attributes, UnknownAttributes = unknown, Properties = properties },
            PrefabDef => new PrefabDef { ClassName = className, UnitName = unitName, Attributes = attributes, UnknownAttributes = unknown, Properties = properties },
            ModelDef => new ModelDef { ClassName = className, UnitName = unitName, Attributes = attributes, UnknownAttributes = unknown, Properties = properties },
            ModManifestDef => new ModManifestDef { ClassName = className, UnitName = unitName, Attributes = attributes, UnknownAttributes = unknown, Properties = properties },
            _ => new UnknownDef { ClassName = className, UnitName = unitName, Attributes = attributes, UnknownAttributes = unknown, Properties = properties },
        };
    }

    public static object? ValueToClr(SiiValue value) => value switch
    {
        SiiString s => s.Value,
        SiiToken t => t.Value,
        SiiNumber n => n.Value,
        SiiBool b => b.Value,
        SiiTuple t => t.Items.Select(ValueToClr).ToList(),
        SiiPlacement p => new Dictionary<string, object?>
        {
            ["position"] = new List<object?> { p.Position.X, p.Position.Y, p.Position.Z },
            ["rotation"] = new List<object?> { p.Rotation.W, p.Rotation.X, p.Rotation.Y, p.Rotation.Z },
        },
        SiiBlock block => block.Attributes
            .GroupBy(a => a.Name, StringComparer.OrdinalIgnoreCase)
            .ToDictionary(g => g.Key,
                g => g.Count() == 1 && !g.First().IsArray
                    ? ValueToClr(g.First().Value)
                    : (object?)g.Select(a => ValueToClr(a.Value)).ToList(),
                StringComparer.OrdinalIgnoreCase),
        _ => value.ToString(),
    };

    // ------------------------------------------------------------ JSON export
    public static string ToJson(IEnumerable<DefObject> objects, bool indented = true)
    {
        var root = new JsonArray();
        foreach (DefObject obj in objects)
        {
            var node = new JsonObject
            {
                ["class"] = obj.ClassName,
                ["unit"] = obj.UnitName,
                ["category"] = CategoryOf(obj.ClassName),
                ["properties"] = ClrToJson(obj.Properties),
                ["unknownAttributes"] = new JsonArray(obj.UnknownAttributes.Select(a => (JsonNode?)AttributeToJson(a)).ToArray()),
                // Full ordered attribute list: the lossless round-trip channel.
                ["attributes"] = new JsonArray(obj.Attributes.Select(a => (JsonNode?)AttributeToJson(a)).ToArray()),
            };
            root.Add(node);
        }
        return root.ToJsonString(new JsonSerializerOptions { WriteIndented = indented });
    }

    private static JsonObject AttributeToJson(SiiAttribute a) => new()
    {
        ["name"] = a.Name,
        ["index"] = a.Index.HasValue ? JsonValue.Create(a.Index.Value) : null,
        ["isArray"] = a.IsArray,
        ["value"] = ValueToJson(a.Value),
    };

    private static JsonNode ValueToJson(SiiValue value) => value switch
    {
        SiiString s => new JsonObject { ["kind"] = "string", ["value"] = s.Value },
        SiiToken t => new JsonObject { ["kind"] = "token", ["value"] = t.Value },
        SiiNumber n => new JsonObject { ["kind"] = "number", ["value"] = n.Value, ["isInteger"] = n.IsInteger },
        SiiBool b => new JsonObject { ["kind"] = "bool", ["value"] = b.Value },
        SiiTuple t => new JsonObject
        {
            ["kind"] = "tuple",
            ["items"] = new JsonArray(t.Items.Select(i => (JsonNode?)ValueToJson(i)).ToArray()),
        },
        SiiPlacement p => new JsonObject
        {
            ["kind"] = "placement",
            ["position"] = new JsonArray(p.Position.X, p.Position.Y, p.Position.Z),
            ["rotation"] = new JsonArray(p.Rotation.W, p.Rotation.X, p.Rotation.Y, p.Rotation.Z),
        },
        SiiBlock block => new JsonObject
        {
            ["kind"] = "block",
            ["attributes"] = new JsonArray(block.Attributes.Select(a => (JsonNode?)AttributeToJson(a)).ToArray()),
            ["units"] = new JsonArray(block.Units.Select(u => (JsonNode?)UnitToJson(u)).ToArray()),
        },
        _ => new JsonObject { ["kind"] = "token", ["value"] = value.ToString() ?? "" },
    };

    private static JsonObject UnitToJson(SiiUnit unit) => new()
    {
        ["class"] = unit.ClassName,
        ["unit"] = unit.Name,
        ["attributes"] = new JsonArray(unit.Attributes.Select(a => (JsonNode?)AttributeToJson(a)).ToArray()),
        ["units"] = new JsonArray(unit.Units.Select(u => (JsonNode?)UnitToJson(u)).ToArray()),
    };

    private static JsonNode? ClrToJson(object? value) => value switch
    {
        null => null,
        string s => JsonValue.Create(s),
        double d => JsonValue.Create(d),
        bool b => JsonValue.Create(b),
        List<object?> list => new JsonArray(list.Select(ClrToJson).ToArray()),
        Dictionary<string, object?> dict => new JsonObject(
            dict.Select(kv => new KeyValuePair<string, JsonNode?>(kv.Key, ClrToJson(kv.Value)))),
        _ => JsonValue.Create(value.ToString()),
    };

    // ------------------------------------------------------------ JSON import
    /// <summary>Rebuilds DTOs from <see cref="ToJson"/> output. When the lossless
    /// "attributes" array is present it is used verbatim; otherwise attributes
    /// are synthesised from "properties".</summary>
    public static IReadOnlyList<DefObject> FromJson(string json)
    {
        JsonNode root = JsonNode.Parse(json) ?? throw new FormatException("Empty JSON document.");
        var array = root as JsonArray ?? throw new FormatException("Expected a JSON array of def objects.");
        var result = new List<DefObject>();
        foreach (JsonNode? node in array)
        {
            if (node is not JsonObject obj) throw new FormatException("Expected JSON objects in the def array.");
            string className = obj["class"]?.GetValue<string>() ?? "";
            string unitName = obj["unit"]?.GetValue<string>() ?? "";
            var unit = new SiiUnit(className, unitName);
            if (obj["attributes"] is JsonArray attrs)
            {
                foreach (JsonNode? a in attrs)
                    unit.Attributes.Add(AttributeFromJson((JsonObject)a!));
            }
            else if (obj["properties"] is JsonObject props)
            {
                foreach ((string name, JsonNode? value) in props)
                {
                    if (value is JsonArray list)
                    {
                        for (int i = 0; i < list.Count; i++)
                            unit.Attributes.Add(new SiiAttribute(name, i, IsArray: true, ClrJsonToValue(list[i])));
                    }
                    else
                    {
                        unit.Attributes.Add(new SiiAttribute(name, null, IsArray: false, ClrJsonToValue(value)));
                    }
                }
            }
            result.Add(TranslateUnit(unit));
        }
        return result;
    }

    private static SiiAttribute AttributeFromJson(JsonObject a)
    {
        string name = a["name"]?.GetValue<string>() ?? "";
        int? index = a["index"] is JsonNode idx ? idx.GetValue<int>() : null;
        bool isArray = a["isArray"]?.GetValue<bool>() ?? false;
        SiiValue value = ValueFromJson((JsonObject)a["value"]!);
        return new SiiAttribute(name, index, isArray, value);
    }

    private static SiiValue ValueFromJson(JsonObject v)
    {
        string kind = v["kind"]?.GetValue<string>() ?? "token";
        return kind switch
        {
            "string" => new SiiString(v["value"]?.GetValue<string>() ?? ""),
            "token" => new SiiToken(v["value"]?.GetValue<string>() ?? ""),
            "number" => new SiiNumber(v["value"]!.GetValue<double>(), v["isInteger"]?.GetValue<bool>() ?? false),
            "bool" => new SiiBool(v["value"]?.GetValue<bool>() ?? false),
            "tuple" => new SiiTuple(((JsonArray)v["items"]!).Select(i => ValueFromJson((JsonObject)i!)).ToList()),
            "placement" => PlacementFromJson(v),
            "block" => new SiiBlock(
                ((JsonArray)v["attributes"]!).Select(a => AttributeFromJson((JsonObject)a!)).ToList(),
                ((JsonArray)v["units"]!).Select(u => UnitFromJson((JsonObject)u!)).ToList()),
            _ => throw new FormatException($"Unknown SII value kind in JSON: '{kind}'."),
        };
    }

    private static SiiPlacement PlacementFromJson(JsonObject v)
    {
        double[] pos = ((JsonArray)v["position"]!).Select(n => n!.GetValue<double>()).ToArray();
        double[] rot = ((JsonArray)v["rotation"]!).Select(n => n!.GetValue<double>()).ToArray();
        return new SiiPlacement(new Vector3D(pos[0], pos[1], pos[2]),
            new Quaternion(rot[0], rot[1], rot[2], rot[3]).Normalized);
    }

    private static SiiUnit UnitFromJson(JsonObject obj)
    {
        var unit = new SiiUnit(obj["class"]?.GetValue<string>() ?? "", obj["unit"]?.GetValue<string>() ?? "");
        if (obj["attributes"] is JsonArray attrs)
            foreach (JsonNode? a in attrs) unit.Attributes.Add(AttributeFromJson((JsonObject)a!));
        if (obj["units"] is JsonArray units)
            foreach (JsonNode? u in units) unit.Units.Add(UnitFromJson((JsonObject)u!));
        return unit;
    }

    private static SiiValue ClrJsonToValue(JsonNode? node) => node switch
    {
        null => new SiiToken("null"),
        JsonValue v when v.TryGetValue<string>(out string? s) => new SiiString(s),
        JsonValue v when v.TryGetValue<bool>(out bool b) => new SiiBool(b),
        JsonValue v when v.TryGetValue<double>(out double d) =>
            new SiiNumber(d, Math.Abs(d - Math.Round(d)) < 1e-9),
        JsonArray list => new SiiTuple(list.Select(ClrJsonToValue).ToList()),
        _ => new SiiString(node.ToJsonString()),
    };

    public static string ToSii(IEnumerable<DefObject> objects)
    {
        var doc = new SiiDocument();
        foreach (DefObject obj in objects) doc.Units.Add(obj.ToSiiUnit());
        return doc.ToSii();
    }

    // ------------------------------------------------- C# DTO code generation
    /// <summary>Generates original C# DTO classes inferred from sample units,
    /// one class per SII class name, with inferred property types.</summary>
    public static string GenerateCSharpDtos(IEnumerable<SiiUnit> samples, string namespaceName = "HTool.Generated")
    {
        var sb = new StringBuilder();
        sb.AppendLine("// Generated by HTool.Scripting DefTranslator — inferred from SII samples.");
        sb.AppendLine("using System.Collections.Generic;");
        sb.AppendLine();
        sb.AppendLine($"namespace {namespaceName};");
        sb.AppendLine();

        foreach (IGrouping<string, SiiUnit> group in samples.GroupBy(u => u.ClassName, StringComparer.OrdinalIgnoreCase))
        {
            string className = ToPascalCase(group.Key) + "Dto";
            sb.AppendLine($"public sealed class {className}");
            sb.AppendLine("{");
            sb.AppendLine("    public string UnitName { get; set; } = \"\";");

            var attrs = group.SelectMany(u => u.Attributes)
                .GroupBy(a => a.Name, StringComparer.OrdinalIgnoreCase);
            foreach (IGrouping<string, SiiAttribute> attr in attrs)
            {
                bool isArray = attr.Any(a => a.IsArray) || attr.Count() > 1
                    && group.Any(u => u.Attributes.Count(x => x.Name.Equals(attr.Key, StringComparison.OrdinalIgnoreCase)) > 1);
                string elementType = InferClrType(attr.Select(a => a.Value));
                string propertyType = isArray ? $"List<{elementType}>" : elementType + "?";
                string initializer = isArray ? " = new();" : "";
                sb.AppendLine($"    public {propertyType} {ToPascalCase(attr.Key)} {{ get; set; }}{initializer}");
            }
            sb.AppendLine("}");
            sb.AppendLine();
        }
        return sb.ToString();
    }

    private static string InferClrType(IEnumerable<SiiValue> values)
    {
        var kinds = values.Select(v => v.Kind).Distinct().ToList();
        if (kinds.Count != 1) return "object";
        return kinds[0] switch
        {
            "string" or "token" => "string",
            "bool" => "bool",
            "number" => values.Cast<SiiNumber>().All(n => n.IsInteger) ? "long" : "double",
            "tuple" => "double[]",
            "placement" => "double[]",
            _ => "object",
        };
    }

    public static string ToPascalCase(string name)
    {
        var parts = name.Split(new[] { '_', '-', '.', ' ' }, StringSplitOptions.RemoveEmptyEntries);
        var sb = new StringBuilder();
        foreach (string part in parts)
        {
            sb.Append(char.ToUpperInvariant(part[0]));
            if (part.Length > 1) sb.Append(part[1..]);
        }
        string result = sb.ToString();
        if (result.Length == 0 || char.IsDigit(result[0])) result = "Def" + result;
        return result;
    }
}
