// HTool.Scripting — ETS2 map sector (.base/.aux/.mbd) reader/writer.
// Layout follows docs/FORMATS.md (community-documented, experimental):
//   header 16 B: u32 version (supported: 1), u32 flags, u64 reserved
//   then u32 item_count, items, u32 node_count, nodes (40 B each)
//   item: u32 type, u64 uid, 57 B kdop bounds, type-specific tail
// Unknown versions/item types are hard errors with the exact offset —
// no guessed skips. Token fields are opaque u64 (shown as hex).
// This layout still has to be validated on the user's real sectors before
// being called complete (same caveat as FORMATS.md).
using System.Buffers.Binary;

namespace HTool.Scripting;

public sealed class MapSectorException : Exception
{
    public long Offset { get; }
    public MapSectorException(string message, long offset)
        : base($"{message} (offset {offset})") => Offset = offset;
}

public abstract class MapItem
{
    public uint TypeId { get; init; }
    public ulong Uid { get; init; }
    /// <summary>57-byte kdop bounds block, preserved verbatim.</summary>
    public byte[] KdopBounds { get; init; } = new byte[57];
    public ulong Token { get; init; }
    public string TokenHex => $"0x{Token:X16}";
}

public sealed class RoadItem : MapItem
{
    public ulong NodeUidA { get; init; }
    public ulong NodeUidB { get; init; }
    public uint Flags { get; init; }
    public float Length { get; init; }
}

public sealed class PrefabItem : MapItem
{
    public ulong NodeUid { get; init; }
    public Vector3D Position { get; init; }
    public float YawDegrees { get; init; }
    public uint Flags { get; init; }
}

public sealed class ModelItem : MapItem
{
    public Vector3D Position { get; init; }
    public float YawDegrees { get; init; }
    public float Scale { get; init; }
    public uint Flags { get; init; }
}

public sealed class CityItem : MapItem
{
    public Vector3D Position { get; init; }
    public uint Flags { get; init; }
    public uint Population { get; init; }
    public float Radius { get; init; }
}

public sealed record MapNode(
    ulong Uid, Vector3D Position, uint Flags, ulong ForwardItemUid, ulong BackwardItemUid);

public sealed class MapSector
{
    public const uint SupportedVersion = 1;
    public const uint TypeRoad = 0x03;
    public const uint TypePrefab = 0x04;
    public const uint TypeModel = 0x05;
    public const uint TypeCity = 0x0C;

    public uint Version { get; init; } = SupportedVersion;
    public uint Flags { get; init; }
    public ulong Reserved { get; init; }
    public List<MapItem> Items { get; } = new();
    public List<MapNode> Nodes { get; } = new();
    /// <summary>Bytes after the node table (recorded, not interpreted).</summary>
    public int TrailingBytes { get; private set; }

    private ref struct Reader
    {
        private readonly ReadOnlySpan<byte> _data;
        public int Pos;
        public Reader(ReadOnlySpan<byte> data) { _data = data; Pos = 0; }
        public int Remaining => _data.Length - Pos;

        public void Need(int count, string what)
        {
            if (Remaining < count)
                throw new MapSectorException($"Truncated sector: expected {count} bytes for {what}, only {Remaining} remain", Pos);
        }
        public uint U32(string what)
        {
            Need(4, what);
            uint v = BinaryPrimitives.ReadUInt32LittleEndian(_data[Pos..]);
            Pos += 4; return v;
        }
        public ulong U64(string what)
        {
            Need(8, what);
            ulong v = BinaryPrimitives.ReadUInt64LittleEndian(_data[Pos..]);
            Pos += 8; return v;
        }
        public float F32(string what)
        {
            Need(4, what);
            float v = BinaryPrimitives.ReadSingleLittleEndian(_data[Pos..]);
            Pos += 4; return v;
        }
        public byte[] Bytes(int count, string what)
        {
            Need(count, what);
            byte[] v = _data.Slice(Pos, count).ToArray();
            Pos += count; return v;
        }
        public Vector3D Vec3(string what) => new(F32(what + ".x"), F32(what + ".y"), F32(what + ".z"));
    }

    public static MapSector Parse(ReadOnlySpan<byte> data)
    {
        var r = new Reader(data);
        uint version = r.U32("header.version");
        if (version != SupportedVersion)
            throw new MapSectorException($"Unsupported map sector version {version} (supported: {SupportedVersion})", 0);
        uint flags = r.U32("header.flags");
        ulong reserved = r.U64("header.reserved");

        var sector = new MapSector { Version = version, Flags = flags, Reserved = reserved };

        uint itemCount = r.U32("item_count");
        if (itemCount > 10_000_000)
            throw new MapSectorException($"Implausible item_count {itemCount}", r.Pos - 4);
        for (uint i = 0; i < itemCount; i++)
            sector.Items.Add(ParseItem(ref r));

        uint nodeCount = r.U32("node_count");
        if (nodeCount > 10_000_000)
            throw new MapSectorException($"Implausible node_count {nodeCount}", r.Pos - 4);
        for (uint i = 0; i < nodeCount; i++)
        {
            int nodeStart = r.Pos;
            ulong uid = r.U64("node.uid");
            Vector3D pos = r.Vec3("node.position");
            uint nodeFlags = r.U32("node.flags");
            ulong forward = r.U64("node.forward_item_uid");
            ulong backward = r.U64("node.backward_item_uid");
            if (r.Pos - nodeStart != 40)
                throw new MapSectorException("Internal error: node is not 40 bytes", nodeStart);
            sector.Nodes.Add(new MapNode(uid, pos, nodeFlags, forward, backward));
        }

        sector.TrailingBytes = r.Remaining;
        return sector;
    }

    private static MapItem ParseItem(ref Reader r)
    {
        int itemStart = r.Pos;
        uint type = r.U32("item.type");
        ulong uid = r.U64("item.uid");
        byte[] kdop = r.Bytes(57, "item.kdop_bounds");

        return type switch
        {
            TypeRoad => new RoadItem
            {
                TypeId = type, Uid = uid, KdopBounds = kdop,
                Token = r.U64("road.token"),
                NodeUidA = r.U64("road.node_uid_a"),
                NodeUidB = r.U64("road.node_uid_b"),
                Flags = r.U32("road.flags"),
                Length = r.F32("road.length"),
            },
            TypePrefab => new PrefabItem
            {
                TypeId = type, Uid = uid, KdopBounds = kdop,
                Token = r.U64("prefab.token"),
                NodeUid = r.U64("prefab.node_uid"),
                Position = r.Vec3("prefab.position"),
                YawDegrees = r.F32("prefab.yaw"),
                Flags = r.U32("prefab.flags"),
            },
            TypeModel => new ModelItem
            {
                TypeId = type, Uid = uid, KdopBounds = kdop,
                Token = r.U64("model.token"),
                Position = r.Vec3("model.position"),
                YawDegrees = r.F32("model.yaw"),
                Scale = r.F32("model.scale"),
                Flags = r.U32("model.flags"),
            },
            TypeCity => new CityItem
            {
                TypeId = type, Uid = uid, KdopBounds = kdop,
                Token = r.U64("city.token"),
                Position = r.Vec3("city.position"),
                Flags = r.U32("city.flags"),
                Population = r.U32("city.population"),
                Radius = r.F32("city.radius"),
            },
            _ => throw new MapSectorException($"Unknown map item type 0x{type:X2} (uid {uid}); refusing to guess its size", itemStart),
        };
    }

    public static MapSector ParseFile(string path) => Parse(File.ReadAllBytes(path));

    /// <summary>.mbd: header + item/node counts only (per FORMATS.md).</summary>
    public static (uint Version, uint Flags, uint ItemCount, uint NodeCount) ParseMbdHeader(ReadOnlySpan<byte> data)
    {
        var r = new Reader(data);
        uint version = r.U32("mbd.version");
        uint flags = r.U32("mbd.flags");
        _ = r.U64("mbd.reserved");
        uint items = r.U32("mbd.item_count");
        uint nodes = r.U32("mbd.node_count");
        return (version, flags, items, nodes);
    }

    /// <summary>Serialises back to the documented layout (round-trip with Parse).</summary>
    public byte[] ToBytes()
    {
        using var ms = new MemoryStream();
        using var w = new BinaryWriter(ms);
        w.Write(Version);
        w.Write(Flags);
        w.Write(Reserved);
        w.Write((uint)Items.Count);
        foreach (MapItem item in Items)
        {
            w.Write(item.TypeId);
            w.Write(item.Uid);
            if (item.KdopBounds.Length != 57)
                throw new MapSectorException($"kdop bounds must be 57 bytes, got {item.KdopBounds.Length}", ms.Position);
            w.Write(item.KdopBounds);
            switch (item)
            {
                case RoadItem road:
                    w.Write(road.Token); w.Write(road.NodeUidA); w.Write(road.NodeUidB);
                    w.Write(road.Flags); w.Write(road.Length);
                    break;
                case PrefabItem prefab:
                    w.Write(prefab.Token); w.Write(prefab.NodeUid);
                    WriteVec(w, prefab.Position); w.Write(prefab.YawDegrees); w.Write(prefab.Flags);
                    break;
                case ModelItem model:
                    w.Write(model.Token); WriteVec(w, model.Position);
                    w.Write(model.YawDegrees); w.Write(model.Scale); w.Write(model.Flags);
                    break;
                case CityItem city:
                    w.Write(city.Token); WriteVec(w, city.Position);
                    w.Write(city.Flags); w.Write(city.Population); w.Write(city.Radius);
                    break;
                default:
                    throw new MapSectorException($"Cannot serialise item type 0x{item.TypeId:X2}", ms.Position);
            }
        }
        w.Write((uint)Nodes.Count);
        foreach (MapNode node in Nodes)
        {
            w.Write(node.Uid);
            WriteVec(w, node.Position);
            w.Write(node.Flags);
            w.Write(node.ForwardItemUid);
            w.Write(node.BackwardItemUid);
        }
        w.Flush();
        return ms.ToArray();
    }

    private static void WriteVec(BinaryWriter w, Vector3D v)
    {
        w.Write((float)v.X); w.Write((float)v.Y); w.Write((float)v.Z);
    }

    /// <summary>Builds a scene graph from positioned items (prefab/model/city),
    /// applying each item's yaw as a Y rotation — handy for scripted edits.</summary>
    public SceneGraph ToSceneGraph()
    {
        var scene = new SceneGraph("sector");
        foreach (MapItem item in Items)
        {
            (Vector3D pos, float yaw, string kind) = item switch
            {
                PrefabItem p => (p.Position, p.YawDegrees, "prefab"),
                ModelItem m => (m.Position, m.YawDegrees, "model"),
                CityItem c => (c.Position, 0f, "city"),
                _ => (Vector3D.Zero, 0f, "road"),
            };
            if (kind == "road") continue;
            var node = new ModelNode($"{kind}:{item.Uid:X}",
                Transform3D.FromEulerDegrees(pos, 0, yaw, 0));
            scene.Add(node);
        }
        return scene;
    }
}

