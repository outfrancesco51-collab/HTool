// HTool.Scripting — EXTERNAL telemetry client for the native SCS SDK plugin.
// The C# code runs outside the game process, always: the producer is the
// native plugin (src/sdk/htool_telemetry_plugin.cpp) writing the shared
// layout in src/sdk/htool_telemetry_shared.h; this client only reads it.
// Sources, in order:
//   1. file path from env HTOOL_TELEMETRY_FILE (tests / mock host / debug)
//   2. Windows named mapping Local\HToolTelemetry (MemoryMappedFile)
//   3. POSIX shm /htool-telemetry (Linux: /dev/shm/htool-telemetry)
// Readers validate magic/version and honour the seqlock (odd sequence =
// write in progress: retry; sequence must be identical before/after).
using System.Buffers.Binary;
using System.IO.MemoryMappedFiles;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace HTool.Scripting;

public enum TelemetrySourceKind
{
    None,
    EnvironmentFile,
    WindowsMapping,
    PosixSharedMemory,
}

public sealed class TelemetryException : Exception
{
    public TelemetryException(string message) : base(message) { }
    public TelemetryException(string message, Exception inner) : base(message, inner) { }
}

/// <summary>One consistent snapshot of HToolTelemetryShared (protocol v1).</summary>
public sealed record TelemetrySnapshot
{
    public uint Magic { get; init; } = TelemetryClient.Magic;
    public uint Version { get; init; } = TelemetryClient.ProtocolVersion;
    public uint Sequence { get; init; }
    public uint Flags { get; init; }
    public bool IsRunning => (Flags & 0x1) != 0;
    public bool IsPaused => (Flags & 0x2) != 0;
    public bool HasJob => (Flags & 0x4) != 0;
    public ulong TimestampMicroseconds { get; init; }
    public ulong Frame { get; init; }
    public string GameId { get; init; } = "";
    public string TruckBrand { get; init; } = "";
    public string TruckName { get; init; } = "";
    public string TrailerName { get; init; } = "";
    public string Cargo { get; init; } = "";
    public string JobSource { get; init; } = "";
    public string JobTarget { get; init; } = "";
    /// <summary>World placement in metres (double precision, as published).</summary>
    public Vector3D Placement { get; init; }
    /// <summary>Heading/pitch/roll in unit-range turns (1.0 = 360 degrees), as published by SCS.</summary>
    public float HeadingTurns { get; init; }
    public float PitchTurns { get; init; }
    public float RollTurns { get; init; }
    public double HeadingDegrees => HeadingTurns * 360.0;
    public double PitchDegrees => PitchTurns * 360.0;
    public double RollDegrees => RollTurns * 360.0;
    public float SpeedMetersPerSecond { get; init; }
    public double SpeedKilometersPerHour => SpeedMetersPerSecond * 3.6;
    public float EngineRpm { get; init; }
    public int Gear { get; init; }
    public int DisplayedGear { get; init; }
    public float FuelLiters { get; init; }
    public float FuelCapacityLiters { get; init; }
    public float AdBlueLiters { get; init; }
    public float NavigationDistanceMeters { get; init; }
    public float NavigationTimeSeconds { get; init; }
    public float NavigationSpeedLimitMetersPerSecond { get; init; }
    public float Steering { get; init; }
    public float Throttle { get; init; }
    public float Brake { get; init; }
    public float Clutch { get; init; }
    public uint InputButtons { get; init; }
    public IReadOnlyList<float> InputAxes { get; init; } = new float[4];
    public string LastGameplayEvent { get; init; } = "";

    /// <summary>Direct mapping heading-&gt;yaw, pitch-&gt;pitch, roll-&gt;roll.
    /// Axis/sign conventions of the game world are the caller's to verify.</summary>
    public Rotation ToRotation() => Rotation.FromEulerDegrees(PitchDegrees, HeadingDegrees, RollDegrees);

    public string ToJson(bool indented = true)
    {
        var node = new JsonObject
        {
            ["magic"] = $"0x{Magic:X8}",
            ["version"] = Version,
            ["sequence"] = Sequence,
            ["flags"] = Flags,
            ["running"] = IsRunning,
            ["paused"] = IsPaused,
            ["hasJob"] = HasJob,
            ["timestampUs"] = TimestampMicroseconds,
            ["frame"] = Frame,
            ["gameId"] = GameId,
            ["truckBrand"] = TruckBrand,
            ["truckName"] = TruckName,
            ["trailerName"] = TrailerName,
            ["cargo"] = Cargo,
            ["jobSource"] = JobSource,
            ["jobTarget"] = JobTarget,
            ["placement"] = new JsonObject
            {
                ["x"] = Placement.X, ["y"] = Placement.Y, ["z"] = Placement.Z,
            },
            ["headingTurns"] = HeadingTurns,
            ["pitchTurns"] = PitchTurns,
            ["rollTurns"] = RollTurns,
            ["headingDegrees"] = HeadingDegrees,
            ["speedMs"] = SpeedMetersPerSecond,
            ["speedKmh"] = SpeedKilometersPerHour,
            ["engineRpm"] = EngineRpm,
            ["gear"] = Gear,
            ["displayedGear"] = DisplayedGear,
            ["fuelLiters"] = FuelLiters,
            ["fuelCapacityLiters"] = FuelCapacityLiters,
            ["adBlueLiters"] = AdBlueLiters,
            ["navigationDistanceMeters"] = NavigationDistanceMeters,
            ["navigationTimeSeconds"] = NavigationTimeSeconds,
            ["navigationSpeedLimitMs"] = NavigationSpeedLimitMetersPerSecond,
            ["steering"] = Steering,
            ["throttle"] = Throttle,
            ["brake"] = Brake,
            ["clutch"] = Clutch,
            ["inputButtons"] = InputButtons,
            ["inputAxes"] = new JsonArray(InputAxes.Select(a => (JsonNode?)JsonValue.Create(a)).ToArray()),
            ["lastGameplayEvent"] = LastGameplayEvent,
        };
        return node.ToJsonString(new JsonSerializerOptions { WriteIndented = indented });
    }

    /// <summary>Serialises to the 624-byte shared layout. Intended for tests,
    /// fixtures and mock hosts — the real producer is the native plugin.</summary>
    public byte[] ToBytes()
    {
        var data = new byte[TelemetryClient.StructSize];
        Span<byte> s = data;
        BinaryPrimitives.WriteUInt32LittleEndian(s[0..], Magic);
        BinaryPrimitives.WriteUInt32LittleEndian(s[4..], Version);
        BinaryPrimitives.WriteUInt32LittleEndian(s[8..], Sequence);
        BinaryPrimitives.WriteUInt32LittleEndian(s[12..], Flags);
        BinaryPrimitives.WriteUInt64LittleEndian(s[16..], TimestampMicroseconds);
        BinaryPrimitives.WriteUInt64LittleEndian(s[24..], Frame);
        WriteString(s.Slice(32, 32), GameId);
        WriteString(s.Slice(64, 64), TruckBrand);
        WriteString(s.Slice(128, 64), TruckName);
        WriteString(s.Slice(192, 64), TrailerName);
        WriteString(s.Slice(256, 64), Cargo);
        WriteString(s.Slice(320, 64), JobSource);
        WriteString(s.Slice(384, 64), JobTarget);
        BinaryPrimitives.WriteDoubleLittleEndian(s[448..], Placement.X);
        BinaryPrimitives.WriteDoubleLittleEndian(s[456..], Placement.Y);
        BinaryPrimitives.WriteDoubleLittleEndian(s[464..], Placement.Z);
        BinaryPrimitives.WriteSingleLittleEndian(s[472..], HeadingTurns);
        BinaryPrimitives.WriteSingleLittleEndian(s[476..], PitchTurns);
        BinaryPrimitives.WriteSingleLittleEndian(s[480..], RollTurns);
        BinaryPrimitives.WriteSingleLittleEndian(s[484..], SpeedMetersPerSecond);
        BinaryPrimitives.WriteSingleLittleEndian(s[488..], EngineRpm);
        BinaryPrimitives.WriteInt32LittleEndian(s[492..], Gear);
        BinaryPrimitives.WriteInt32LittleEndian(s[496..], DisplayedGear);
        BinaryPrimitives.WriteSingleLittleEndian(s[500..], FuelLiters);
        BinaryPrimitives.WriteSingleLittleEndian(s[504..], FuelCapacityLiters);
        BinaryPrimitives.WriteSingleLittleEndian(s[508..], AdBlueLiters);
        BinaryPrimitives.WriteSingleLittleEndian(s[512..], NavigationDistanceMeters);
        BinaryPrimitives.WriteSingleLittleEndian(s[516..], NavigationTimeSeconds);
        BinaryPrimitives.WriteSingleLittleEndian(s[520..], NavigationSpeedLimitMetersPerSecond);
        BinaryPrimitives.WriteSingleLittleEndian(s[524..], Steering);
        BinaryPrimitives.WriteSingleLittleEndian(s[528..], Throttle);
        BinaryPrimitives.WriteSingleLittleEndian(s[532..], Brake);
        BinaryPrimitives.WriteSingleLittleEndian(s[536..], Clutch);
        BinaryPrimitives.WriteUInt32LittleEndian(s[540..], InputButtons);
        for (int i = 0; i < 4; i++)
            BinaryPrimitives.WriteSingleLittleEndian(s[(544 + i * 4)..],
                i < InputAxes.Count ? InputAxes[i] : 0f);
        WriteString(s.Slice(560, 64), LastGameplayEvent);
        return data;
    }

    private static void WriteString(Span<byte> destination, string value)
    {
        destination.Clear();
        byte[] bytes = Encoding.UTF8.GetBytes(value ?? "");
        bytes.AsSpan(0, Math.Min(bytes.Length, destination.Length - 1)).CopyTo(destination);
    }
}

/// <summary>External reader for the native plugin's shared telemetry.
/// Never loaded inside ETS2/ATS; it attaches from a separate process.</summary>
public sealed class TelemetryClient : IDisposable
{
    public const uint Magic = 0x48544C4Du; // "HTLM"
    public const uint ProtocolVersion = 1u;
    public const int StructSize = 624;
    public const string EnvironmentVariable = "HTOOL_TELEMETRY_FILE";
    public const string WindowsMappingName = @"Local\HToolTelemetry";
    public const string PosixShmName = "/htool-telemetry";
    public const string LinuxShmPath = "/dev/shm/htool-telemetry";

    private readonly FileStream? _file;
    private readonly MemoryMappedFile? _mapping;
    private readonly MemoryMappedViewAccessor? _accessor;
    private bool _disposed;

    public TelemetrySourceKind SourceKind { get; }
    public string SourceDescription { get; }
    public int MaxSeqlockAttempts { get; init; } = 100;

    private TelemetryClient(TelemetrySourceKind kind, string description,
        FileStream? file = null, MemoryMappedFile? mapping = null, MemoryMappedViewAccessor? accessor = null)
    {
        SourceKind = kind;
        SourceDescription = description;
        _file = file; _mapping = mapping; _accessor = accessor;
    }

    /// <summary>Opens the first available source (env file, then OS shared memory).
    /// Returns false with a human-readable reason when telemetry is absent —
    /// e.g. the game/plugin is not running.</summary>
    public static bool TryOpenDefault(out TelemetryClient? client, out string reason)
    {
        string? envPath = Environment.GetEnvironmentVariable(EnvironmentVariable);
        if (!string.IsNullOrWhiteSpace(envPath))
        {
            if (File.Exists(envPath))
            {
                client = OpenFile(envPath, TelemetrySourceKind.EnvironmentFile);
                reason = "";
                return true;
            }
            client = null;
            reason = $"{EnvironmentVariable} is set to '{envPath}' but that file does not exist.";
            return false;
        }

        if (OperatingSystem.IsWindows())
        {
            try
            {
                var mapping = MemoryMappedFile.OpenExisting(WindowsMappingName, MemoryMappedFileRights.Read);
                var accessor = mapping.CreateViewAccessor(0, StructSize, MemoryMappedFileAccess.Read);
                client = new TelemetryClient(TelemetrySourceKind.WindowsMapping,
                    $"Windows mapping {WindowsMappingName}", mapping: mapping, accessor: accessor);
                reason = "";
                return true;
            }
            catch (Exception ex) when (ex is FileNotFoundException or IOException or UnauthorizedAccessException)
            {
                client = null;
                reason = $"Windows mapping {WindowsMappingName} not found (game/plugin not running?): {ex.Message}";
                return false;
            }
        }

        if (OperatingSystem.IsLinux())
        {
            if (File.Exists(LinuxShmPath))
            {
                client = OpenFile(LinuxShmPath, TelemetrySourceKind.PosixSharedMemory);
                reason = "";
                return true;
            }
            client = null;
            reason = $"POSIX shm {PosixShmName} ({LinuxShmPath}) not found (game/plugin not running?).";
            return false;
        }

        client = null;
        reason = $"No telemetry source on this OS; set {EnvironmentVariable} to a telemetry file.";
        return false;
    }

    public static TelemetryClient OpenFile(string path,
        TelemetrySourceKind kind = TelemetrySourceKind.EnvironmentFile)
    {
        var stream = new FileStream(path, FileMode.Open, FileAccess.Read,
            FileShare.ReadWrite | FileShare.Delete);
        return new TelemetryClient(kind, $"file {Path.GetFullPath(path)}", file: stream);
    }

    /// <summary>Convenience one-shot: open default source, read one snapshot, close.</summary>
    public static bool TryReadDefault(out TelemetrySnapshot? snapshot, out string sourceOrReason)
    {
        if (!TryOpenDefault(out TelemetryClient? client, out string reason))
        {
            snapshot = null;
            sourceOrReason = reason;
            return false;
        }
        using (client)
        {
            snapshot = client!.ReadSnapshot();
            sourceOrReason = client.SourceDescription;
            return true;
        }
    }

    private void ReadRaw(long offset, Span<byte> destination)
    {
        ObjectDisposedException.ThrowIf(_disposed, this);
        if (_accessor is not null)
        {
            byte[] buffer = new byte[destination.Length];
            int read = _accessor.ReadArray(offset, buffer, 0, buffer.Length);
            if (read != buffer.Length)
                throw new TelemetryException($"Short read from {SourceDescription}: {read}/{buffer.Length} bytes.");
            buffer.CopyTo(destination);
            return;
        }
        lock (_file!)
        {
            _file.Seek(offset, SeekOrigin.Begin);
            int total = 0;
            while (total < destination.Length)
            {
                int read = _file.Read(destination[total..]);
                if (read == 0)
                    throw new TelemetryException(
                        $"Telemetry source {SourceDescription} is too small: expected at least {StructSize} bytes.");
                total += read;
            }
        }
    }

    private uint ReadSequence()
    {
        Span<byte> buffer = stackalloc byte[4];
        ReadRaw(8, buffer);
        return BinaryPrimitives.ReadUInt32LittleEndian(buffer);
    }

    /// <summary>Reads one consistent snapshot honouring the seqlock protocol.</summary>
    public TelemetrySnapshot ReadSnapshot()
    {
        var data = new byte[StructSize];
        for (int attempt = 0; attempt < MaxSeqlockAttempts; attempt++)
        {
            uint before = ReadSequence();
            if ((before & 1) != 0)
            {
                Thread.Yield(); // write in progress
                continue;
            }
            ReadRaw(0, data);
            uint after = ReadSequence();
            if (before == after)
                return Parse(data);
            Thread.Yield();
        }
        throw new TelemetryException(
            $"Telemetry seqlock did not stabilise after {MaxSeqlockAttempts} attempts ({SourceDescription}).");
    }

    public bool TryReadSnapshot(out TelemetrySnapshot? snapshot, out string error)
    {
        try
        {
            snapshot = ReadSnapshot();
            error = "";
            return true;
        }
        catch (Exception ex)
        {
            snapshot = null;
            error = ex.Message;
            return false;
        }
    }

    /// <summary>Parses and validates one 624-byte block (magic, version, even sequence).</summary>
    public static TelemetrySnapshot Parse(ReadOnlySpan<byte> data)
    {
        if (data.Length < StructSize)
            throw new TelemetryException($"Telemetry block too small: {data.Length} bytes (expected {StructSize}).");
        uint magic = BinaryPrimitives.ReadUInt32LittleEndian(data[0..]);
        if (magic != Magic)
            throw new TelemetryException($"Bad telemetry magic 0x{magic:X8} (expected 0x{Magic:X8} \"HTLM\").");
        uint version = BinaryPrimitives.ReadUInt32LittleEndian(data[4..]);
        if (version != ProtocolVersion)
            throw new TelemetryException($"Unsupported telemetry version {version} (expected {ProtocolVersion}).");
        uint sequence = BinaryPrimitives.ReadUInt32LittleEndian(data[8..]);
        if ((sequence & 1) != 0)
            throw new TelemetryException("Telemetry write in progress (odd seqlock sequence); retry the read.");

        return new TelemetrySnapshot
        {
            Magic = magic,
            Version = version,
            Sequence = sequence,
            Flags = BinaryPrimitives.ReadUInt32LittleEndian(data[12..]),
            TimestampMicroseconds = BinaryPrimitives.ReadUInt64LittleEndian(data[16..]),
            Frame = BinaryPrimitives.ReadUInt64LittleEndian(data[24..]),
            GameId = ReadString(data.Slice(32, 32)),
            TruckBrand = ReadString(data.Slice(64, 64)),
            TruckName = ReadString(data.Slice(128, 64)),
            TrailerName = ReadString(data.Slice(192, 64)),
            Cargo = ReadString(data.Slice(256, 64)),
            JobSource = ReadString(data.Slice(320, 64)),
            JobTarget = ReadString(data.Slice(384, 64)),
            Placement = new Vector3D(
                BinaryPrimitives.ReadDoubleLittleEndian(data[448..]),
                BinaryPrimitives.ReadDoubleLittleEndian(data[456..]),
                BinaryPrimitives.ReadDoubleLittleEndian(data[464..])),
            HeadingTurns = BinaryPrimitives.ReadSingleLittleEndian(data[472..]),
            PitchTurns = BinaryPrimitives.ReadSingleLittleEndian(data[476..]),
            RollTurns = BinaryPrimitives.ReadSingleLittleEndian(data[480..]),
            SpeedMetersPerSecond = BinaryPrimitives.ReadSingleLittleEndian(data[484..]),
            EngineRpm = BinaryPrimitives.ReadSingleLittleEndian(data[488..]),
            Gear = BinaryPrimitives.ReadInt32LittleEndian(data[492..]),
            DisplayedGear = BinaryPrimitives.ReadInt32LittleEndian(data[496..]),
            FuelLiters = BinaryPrimitives.ReadSingleLittleEndian(data[500..]),
            FuelCapacityLiters = BinaryPrimitives.ReadSingleLittleEndian(data[504..]),
            AdBlueLiters = BinaryPrimitives.ReadSingleLittleEndian(data[508..]),
            NavigationDistanceMeters = BinaryPrimitives.ReadSingleLittleEndian(data[512..]),
            NavigationTimeSeconds = BinaryPrimitives.ReadSingleLittleEndian(data[516..]),
            NavigationSpeedLimitMetersPerSecond = BinaryPrimitives.ReadSingleLittleEndian(data[520..]),
            Steering = BinaryPrimitives.ReadSingleLittleEndian(data[524..]),
            Throttle = BinaryPrimitives.ReadSingleLittleEndian(data[528..]),
            Brake = BinaryPrimitives.ReadSingleLittleEndian(data[532..]),
            Clutch = BinaryPrimitives.ReadSingleLittleEndian(data[536..]),
            InputButtons = BinaryPrimitives.ReadUInt32LittleEndian(data[540..]),
            InputAxes = new[]
            {
                BinaryPrimitives.ReadSingleLittleEndian(data[544..]),
                BinaryPrimitives.ReadSingleLittleEndian(data[548..]),
                BinaryPrimitives.ReadSingleLittleEndian(data[552..]),
                BinaryPrimitives.ReadSingleLittleEndian(data[556..]),
            },
            LastGameplayEvent = ReadString(data.Slice(560, 64)),
        };
    }

    private static string ReadString(ReadOnlySpan<byte> field)
    {
        int nul = field.IndexOf((byte)0);
        if (nul >= 0) field = field[..nul];
        return Encoding.UTF8.GetString(field).Trim();
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        _accessor?.Dispose();
        _mapping?.Dispose();
        _file?.Dispose();
    }
}
