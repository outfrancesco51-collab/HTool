// HTool.Scripting tests — console runner with own assertions (no external
// test framework / NuGet). Exit code 0 = all passed.
using System.IO.Compression;
using System.Text;
using HTool.Scripting;

int passed = 0, failed = 0;
var failures = new List<string>();

void Check(string name, bool condition, string detail = "")
{
    if (condition) { passed++; Console.WriteLine($"PASS {name}"); }
    else
    {
        failed++;
        failures.Add(name);
        Console.WriteLine($"FAIL {name}{(detail.Length > 0 ? " — " + detail : "")}");
    }
}

void CheckThrows<T>(string name, Action action) where T : Exception
{
    try { action(); Check(name, false, $"expected {typeof(T).Name}, nothing thrown"); }
    catch (T) { Check(name, true); }
    catch (Exception ex) { Check(name, false, $"expected {typeof(T).Name}, got {ex.GetType().Name}: {ex.Message}"); }
}

bool Approx(double a, double b, double eps = 1e-6) => Math.Abs(a - b) <= eps;

string tempRoot = Path.Combine(Path.GetTempPath(), "htool-scripting-tests-" + Guid.NewGuid().ToString("N"));
Directory.CreateDirectory(tempRoot);

try
{
    // ---------------------------------------------------------- SII parse
    const string siiText = """
        SiiNunit
        {
        # comment
        vehicle : vehicle.tractor.volvo.fh16
        {
            data_path: "/def/vehicle/truck/volvo.fh16/data.sii"
            accessories[]: .engine
            accessories[]: .gearbox
            info[]: "line \"quoted\" text"
            coords: (1, 2.5, -3) (1; 0, 0, 0)
            tint: (&3f800000, 0.5, 0)
            custom_unknown_attr: 42
        }
        vehicle_accessory : .engine
        {
            data_path: "/def/vehicle/truck/volvo.fh16/engine/d13.sii"
            price: 12500
            unlock: 10
            icon: "engine_volvo"
            suitable_for[]: "vehicle.tractor.volvo.fh16"
        }
        cargo_data : cargo.cars
        {
            name: "Cars"
            mass: 1500.5
            fragile: true
            body_types[]: curtainsider
            body_types[]: reefer
        }
        city_data : city.napoli
        {
            city_name: "Napoli"
            country: country.italy
            population: 914000
        }
        mod_package : .package_name
        {
            display_name: "My Mod"
            author: "Francy"
            package_version: "1.0"
            category[]: "truck"
        }
        totally_unknown_class : .thing
        {
            whatever: token.value
            nested: {
                inner: 7
            }
        }
        }
        """;

    SiiDocument doc = SiiDocument.Parse(siiText);
    Check("sii.unit-count", doc.Units.Count == 6, $"got {doc.Units.Count}");
    SiiUnit vehicle = doc.Units[0];
    Check("sii.vehicle-name", vehicle.ClassName == "vehicle" && vehicle.Name == "vehicle.tractor.volvo.fh16");
    Check("sii.string", vehicle.GetString("data_path") == "/def/vehicle/truck/volvo.fh16/data.sii");
    Check("sii.array-append", vehicle.GetStringArray("accessories").SequenceEqual(new[] { ".engine", ".gearbox" }));
    Check("sii.string-escape", vehicle.GetStringArray("info")[0] == "line \"quoted\" text");
    Check("sii.placement", vehicle.Get("coords") is SiiPlacement p
        && p.Position.ApproxEquals(new Vector3D(1, 2.5, -3)) && p.Rotation.ApproxEquals(Quaternion.Identity));
    Check("sii.hex-float", vehicle.Get("tint") is SiiTuple t
        && t.Items[0] is SiiNumber n && Approx(n.Value, 1.0));
    Check("sii.bool", doc.Units[2].GetBool("fragile") == true);
    Check("sii.token", doc.Units[5].GetString("whatever") == "token.value");
    Check("sii.nested-block", doc.Units[5].Get("nested") is SiiBlock b
        && b.Attributes[0].Value is SiiNumber inner && inner.Value == 7);

    // Indexed arrays + include resolution + cycle guard.
    SiiDocument indexed = SiiDocument.Parse("""
        SiiNunit
        {
        @include "/def/included.sii"
        model_data : model.test
        {
            model_desc: "/model/test.pmd"
            lod_dist[1]: 200
            lod_dist[0]: 50
        }
        }
        """, new SiiParseOptions
    {
        IncludeResolver = path => path == "/def/included.sii"
            ? "SiiNunit\n{\nprefab_model : prefab.test\n{\n prefab_desc: \"/prefab/test.ppd\"\n category: \"company\"\n}\n}\n"
            : null,
    });
    Check("sii.include", indexed.Units.Any(u => u.ClassName == "prefab_model"));
    SiiUnit model = indexed.Units.First(u => u.ClassName == "model_data");
    Check("sii.array-indexed-order",
        model.GetArray("lod_dist").Cast<SiiNumber>().Select(x => x.Value).SequenceEqual(new[] { 50.0, 200.0 }));

    CheckThrows<SiiParseException>("sii.include-cycle", () => SiiDocument.Parse(
        "SiiNunit\n{\n@include \"a.sii\"\n}\n",
        new SiiParseOptions { IncludeResolver = _ => "SiiNunit\n{\n@include \"a.sii\"\n}\n" }));
    CheckThrows<SiiParseException>("sii.binary-refused", () =>
        SiiDocument.ParseBytes(Encoding.ASCII.GetBytes("ScsC....binary....")));
    CheckThrows<SiiParseException>("sii.syntax-error", () =>
        SiiDocument.Parse("SiiNunit\n{\nvehicle : .x\n{\n data_path \"/missing/colon\"\n}\n}\n"));

    // SII writer round-trip.
    SiiDocument reparsed = SiiDocument.Parse(doc.ToSii());
    Check("sii.write-roundtrip", reparsed.Units.Count == doc.Units.Count
        && reparsed.Units[0].GetString("data_path") == vehicle.GetString("data_path")
        && reparsed.Units[0].Get("coords") is SiiPlacement);

    // ---------------------------------------------------------- translator
    IReadOnlyList<DefObject> objects = DefTranslator.Translate(doc);
    Check("def.vehicle-typed", objects[0] is VehicleDef v
        && v.Brand == "volvo" && v.Model == "fh16" && v.Accessories.Count == 2);
    Check("def.accessory-typed", objects[1] is AccessoryDef a && a.Price == 12500 && a.Unlock == 10);
    Check("def.cargo-typed", objects[2] is CargoDef c && Approx(c.Mass ?? 0, 1500.5) && c.Fragile == true
        && c.BodyTypes.SequenceEqual(new[] { "curtainsider", "reefer" }));
    Check("def.city-typed", objects[3] is CityDef city && city.CityName == "Napoli" && city.Population == 914000);
    Check("def.manifest-typed", objects[4] is ModManifestDef m && m.DisplayName == "My Mod" && m.Categories.Contains("truck"));
    Check("def.unknown-class", objects[5] is UnknownDef
        && objects[5].UnknownAttributes.Count == objects[5].Attributes.Count);
    Check("def.unknown-attr-preserved", objects[0].UnknownAttributes.Any(x => x.Name == "custom_unknown_attr"));

    // SII -> JSON -> SII round-trip.
    string json = DefTranslator.ToJson(objects);
    IReadOnlyList<DefObject> fromJson = DefTranslator.FromJson(json);
    string siiAgain = DefTranslator.ToSii(fromJson);
    SiiDocument roundTrip = SiiDocument.Parse(siiAgain);
    Check("def.json-roundtrip-units", roundTrip.Units.Count == doc.Units.Count);
    Check("def.json-roundtrip-values",
        roundTrip.Units[0].GetString("data_path") == "/def/vehicle/truck/volvo.fh16/data.sii"
        && roundTrip.Units[0].Get("custom_unknown_attr") is SiiNumber u && u.Value == 42
        && roundTrip.Units[1].GetInt64("price") == 12500
        && roundTrip.Units[2].GetBool("fragile") == true
        && roundTrip.Units[5].Get("nested") is SiiBlock);
    Check("def.json-has-categories", json.Contains("\"category\": \"vehicle\"") && json.Contains("\"category\": \"unknown\""));

    string generated = DefTranslator.GenerateCSharpDtos(doc.Units);
    Check("def.generate-csharp-dto", generated.Contains("class VehicleDto")
        && generated.Contains("List<string> Accessories")
        && generated.Contains("long? Price"));

    // ---------------------------------------------------------- math / scene
    Quaternion yaw90 = Quaternion.FromAxisAngleDegrees(Vector3D.UnitY, 90);
    Check("math.quaternion-90y", yaw90.Rotate(Vector3D.UnitX).ApproxEquals(new Vector3D(0, 0, -1), 1e-9),
        yaw90.Rotate(Vector3D.UnitX).ToString());
    Check("math.quaternion-90z", Quaternion.FromAxisAngleDegrees(Vector3D.UnitZ, 90)
        .Rotate(Vector3D.UnitX).ApproxEquals(Vector3D.UnitY, 1e-9));
    (double pitch, double yaw, double roll) = Quaternion.FromEulerDegrees(10, 40, -5).ToEulerDegrees();
    Check("math.euler-roundtrip", Approx(pitch, 10, 1e-9) && Approx(yaw, 40, 1e-9) && Approx(roll, -5, 1e-9),
        $"({pitch}, {yaw}, {roll})");
    Check("math.matrix-matches-quaternion",
        yaw90.ToMatrix().TransformPoint(Vector3D.UnitX).ApproxEquals(new Vector3D(0, 0, -1), 1e-9));
    var transform = Transform3D.FromEulerDegrees(new Vector3D(10, 0, 0), 0, 90, 0);
    Check("math.transform-apply-inverse",
        transform.Inverse().Apply(transform.Apply(new Vector3D(1, 2, 3)))
            .ApproxEquals(new Vector3D(1, 2, 3), 1e-9));

    var scene = new SceneGraph("truck");
    ModelNode cab = scene.Add(new ModelNode("cab", Transform3D.FromPosition(new Vector3D(0, 1, 0))));
    ModelNode mirror = cab.AddChild(new ModelNode("mirror", Transform3D.FromPosition(new Vector3D(1, 0, 0))));
    cab.RotateEulerDegrees(0, 90, 0);
    Check("scene.world-after-rotate", mirror.WorldPosition.ApproxEquals(new Vector3D(0, 1, -1), 1e-9),
        mirror.WorldPosition.ToString());
    Check("scene.find", scene.Find("MIRROR") is not null && scene.Flatten().Count == 3);

    // ---------------------------------------------------------- ZIP .scs fixture
    string zipPath = Path.Combine(tempRoot, "mod.scs");
    using (var fs = new FileStream(zipPath, FileMode.Create))
    using (var zip = new ZipArchive(fs, ZipArchiveMode.Create))
    {
        void AddEntry(string name, string content)
        {
            ZipArchiveEntry entry = zip.CreateEntry(name, CompressionLevel.Optimal);
            using StreamWriter writer = new(entry.Open());
            writer.Write(content);
        }
        AddEntry("manifest.sii", "SiiNunit\n{\nmod_package : .package_name\n{\n display_name: \"Zip Mod\"\n}\n}\n");
        AddEntry("def/vehicle/truck/test.sii", siiText);
        AddEntry("vehicle/truck/test/model.mat",
            "material : \"eut2.dif.spec\"\n{\n texture[0] : \"/vehicle/truck/test/tex.tobj\"\n texture_name[0] : \"texture_base\"\n}\n");
    }
    Check("scs.zip-magic", ScsArchive.DetectKind(zipPath) == ScsArchiveKind.Zip);
    using (ScsArchive archive = ScsArchive.Open(zipPath))
    {
        Check("scs.zip-entries", archive.Entries.Count(e => !e.IsDirectory) == 3);
        Check("scs.zip-read", archive.ReadEntryText("manifest.sii").Contains("Zip Mod"));
        string extractDir = Path.Combine(tempRoot, "extracted");
        Check("scs.zip-extract", archive.ExtractTo(extractDir) == 3
            && File.Exists(Path.Combine(extractDir, "def", "vehicle", "truck", "test.sii")));

        // VFS overlay: folder overrides archive.
        string overlayDir = Path.Combine(tempRoot, "overlay");
        Directory.CreateDirectory(overlayDir);
        File.WriteAllText(Path.Combine(overlayDir, "manifest.sii"), "override");
        var vfs = new VirtualFileSystem().MountArchive(archive).MountDirectory(overlayDir);
        Check("vfs.overlay-wins", vfs.ReadText("manifest.sii") == "override");
        Check("vfs.exists-list-search", vfs.Exists("def/vehicle/truck/test.sii")
            && vfs.List("def").Count == 1
            && vfs.Search("*.mat").Count == 1
            && vfs.Search("vehicle").Count >= 1);
        Check("vfs.read-sii", vfs.ReadSii("def/vehicle/truck/test.sii").Units.Count == 6);
    }

    // Zip-slip must be refused at open time.
    string evilPath = Path.Combine(tempRoot, "evil.scs");
    using (var fs = new FileStream(evilPath, FileMode.Create))
    using (var zip = new ZipArchive(fs, ZipArchiveMode.Create))
    {
        ZipArchiveEntry entry = zip.CreateEntry("../evil.txt");
        using StreamWriter writer = new(entry.Open());
        writer.Write("pwned");
    }
    CheckThrows<ScsArchiveException>("scs.zip-slip-refused", () => ScsArchive.Open(evilPath).Dispose());

    // ---------------------------------------------------------- HashFS detect + fake tool
    string hashFsPath = Path.Combine(tempRoot, "base.scs");
    byte[] hashFsHead = new byte[64];
    Encoding.ASCII.GetBytes("SCS#").CopyTo(hashFsHead, 0);
    hashFsHead[4] = 2; // version u16 LE = 2
    File.WriteAllBytes(hashFsPath, hashFsHead);
    Check("scs.hashfs-v2-magic", ScsArchive.DetectKind(hashFsPath) == ScsArchiveKind.HashFsV2);
    hashFsHead[4] = 1;
    Check("scs.hashfs-v1-magic", ScsArchive.DetectKind(hashFsHead) == ScsArchiveKind.HashFsV1);
    hashFsHead[4] = 2;
    File.WriteAllBytes(hashFsPath, hashFsHead);

    CheckThrows<ScsArchiveException>("scs.hashfs-no-tool-refused", () =>
        ScsArchive.Open(hashFsPath, new ScsArchiveOptions
        {
            CacheDirectory = Path.Combine(tempRoot, "cache-empty"),
            ExternalToolPath = Path.Combine(tempRoot, "definitely-missing-extractor"),
        }).Dispose());

    if (OperatingSystem.IsLinux() || OperatingSystem.IsMacOS())
    {
        // Fake extractor: a shell script honouring "{archive} {output}".
        string fakeTool = Path.Combine(tempRoot, "scs-extract");
        File.WriteAllText(fakeTool,
            "#!/bin/sh\n" +
            "mkdir -p \"$2/def\"\n" +
            "printf 'SiiNunit\\n{\\n}\\n' > \"$2/def/from-hashfs.sii\"\n" +
            "printf 'hello' > \"$2/readme.txt\"\n");
        File.SetUnixFileMode(fakeTool,
            UnixFileMode.UserRead | UnixFileMode.UserWrite | UnixFileMode.UserExecute);

        string cacheDir = Path.Combine(tempRoot, "cache");
        var hashOptions = new ScsArchiveOptions
        {
            ExternalToolPath = fakeTool,
            CacheDirectory = cacheDir,
            ExternalToolTimeout = TimeSpan.FromSeconds(30),
        };
        using (ScsArchive archive = ScsArchive.Open(hashFsPath, hashOptions))
        {
            Check("scs.hashfs-fake-tool-entries", archive.Kind == ScsArchiveKind.HashFsV2
                && archive.Contains("def/from-hashfs.sii")
                && archive.ReadEntryText("readme.txt") == "hello");
            Check("scs.hashfs-cache-keyed-by-sha256",
                Directory.Exists(Path.Combine(cacheDir, archive.Sha256))
                && archive.Sha256 == ScsArchive.ComputeSha256(hashFsPath));
        }
        // Second open must hit the cache even if the tool disappears.
        File.Delete(fakeTool);
        using (ScsArchive archive = ScsArchive.Open(hashFsPath, hashOptions))
            Check("scs.hashfs-cache-reuse", archive.Contains("readme.txt"));
    }
    else
    {
        Console.WriteLine("SKIP scs.hashfs-fake-tool (non-POSIX test host)");
    }

    // ---------------------------------------------------------- map sector
    var sector = new MapSector { Flags = 3 };
    sector.Items.Add(new RoadItem
    {
        TypeId = MapSector.TypeRoad, Uid = 100, Token = 0xABC,
        NodeUidA = 1, NodeUidB = 2, Flags = 5, Length = 123.5f,
    });
    sector.Items.Add(new PrefabItem
    {
        TypeId = MapSector.TypePrefab, Uid = 101, Token = 0xDEF,
        NodeUid = 1, Position = new Vector3D(10, 2, -30), YawDegrees = 45, Flags = 1,
    });
    sector.Items.Add(new ModelItem
    {
        TypeId = MapSector.TypeModel, Uid = 102, Token = 7,
        Position = new Vector3D(-5, 0, 8), YawDegrees = -90, Scale = 1.5f, Flags = 0,
    });
    sector.Items.Add(new CityItem
    {
        TypeId = MapSector.TypeCity, Uid = 103, Token = 9,
        Position = new Vector3D(1000, 0, 2000), Flags = 2, Population = 50000, Radius = 800,
    });
    sector.Nodes.Add(new MapNode(1, new Vector3D(0, 0, 0), 0, 100, 0));
    sector.Nodes.Add(new MapNode(2, new Vector3D(0, 0, -100), 0, 0, 100));

    MapSector parsedSector = MapSector.Parse(sector.ToBytes());
    Check("sector.roundtrip", parsedSector.Items.Count == 4 && parsedSector.Nodes.Count == 2
        && parsedSector.Items[0] is RoadItem r && Approx(r.Length, 123.5)
        && parsedSector.Items[1] is PrefabItem pf && pf.Position.ApproxEquals(new Vector3D(10, 2, -30))
        && Approx(pf.YawDegrees, 45)
        && parsedSector.Items[3] is CityItem ci && ci.Population == 50000
        && parsedSector.TrailingBytes == 0);
    Check("sector.scene-graph", parsedSector.ToSceneGraph().Flatten().Count == 4); // root + 3 positioned
    CheckThrows<MapSectorException>("sector.unknown-type-refused", () =>
    {
        byte[] bytes = sector.ToBytes();
        bytes[20] = 0x7F; // first item type (header 16 + item_count 4)
        MapSector.Parse(bytes);
    });
    CheckThrows<MapSectorException>("sector.bad-version-refused", () =>
    {
        byte[] bytes = sector.ToBytes();
        bytes[0] = 99;
        MapSector.Parse(bytes);
    });

    // ---------------------------------------------------------- material / tobj / dds
    Material material = Material.Parse(
        "material : \"eut2.dif.spec.add.env\"\n{\n" +
        " texture[0] : \"/vehicle/truck/x/base.tobj\"\n texture_name[0] : \"texture_base\"\n" +
        " texture[1] : \"/vehicle/truck/x/env.tobj\"\n texture_name[1] : \"texture_reflection\"\n}\n");
    Check("material.parse", material.Effect == "eut2.dif.spec.add.env"
        && material.Textures.Count == 2
        && material.Textures[0].TexturePath == "/vehicle/truck/x/base.tobj"
        && material.Textures[1].TextureName == "texture_reflection");

    Tobj tobj = Tobj.ParseText("map\t2d\n\t/vehicle/truck/x/base.dds\naddr\n\tclamp_to_edge\n\tclamp_to_edge\n");
    Check("tobj.text", !tobj.IsBinary && tobj.MapType == "2d"
        && tobj.TexturePath == "/vehicle/truck/x/base.dds" && tobj.AddressModes.Count == 2);
    byte[] binaryTobj = new byte[64];
    Encoding.ASCII.GetBytes("/vehicle/truck/x/base.dds").CopyTo(binaryTobj, 20);
    Tobj binary = Tobj.Parse(binaryTobj);
    Check("tobj.binary-heuristic-declared", binary.IsBinary && binary.Confidence == "low"
        && binary.TexturePath == "/vehicle/truck/x/base.dds");

    byte[] dds = new byte[128];
    Encoding.ASCII.GetBytes("DDS ").CopyTo(dds, 0);
    BitConverter.GetBytes(124u).CopyTo(dds, 4);
    BitConverter.GetBytes(256u).CopyTo(dds, 12); // height
    BitConverter.GetBytes(512u).CopyTo(dds, 16); // width
    BitConverter.GetBytes(10u).CopyTo(dds, 28);  // mips
    BitConverter.GetBytes(32u).CopyTo(dds, 76);  // pf size
    Encoding.ASCII.GetBytes("DXT5").CopyTo(dds, 84);
    DdsHeader header = DdsHeader.Parse(dds);
    Check("dds.header", header.Width == 512 && header.Height == 256
        && header.FormatName.StartsWith("BC3") && header.MipLevels().Count == 10
        && header.MipLevels()[1] == (256, 128) && header.EstimatePayloadBytes() > 0);

    // ---------------------------------------------------------- script context
    string allowedDir = Path.Combine(tempRoot, "allowed");
    Directory.CreateDirectory(allowedDir);
    var ctx = new ScriptContext(new ScriptContextOptions { AllowedRoots = new[] { allowedDir } });
    ctx.WriteText(Path.Combine(allowedDir, "out.txt"), "ok");
    Check("context.allowed-write-read", ctx.ReadText(Path.Combine(allowedDir, "out.txt")) == "ok");
    CheckThrows<UnauthorizedAccessException>("context.escape-refused", () =>
        ctx.ReadText(Path.Combine(tempRoot, "outside.txt")));
    CheckThrows<UnauthorizedAccessException>("context.dotdot-refused", () =>
        ctx.ResolveAllowedPath(Path.Combine(allowedDir, "..", "outside.txt")));

    // ---------------------------------------------------------- telemetry (external client)
    // Prefer the mock-host fixture when present; otherwise generate a
    // conforming 624-byte file with the snapshot serializer and read it back.
    string? envFixture = Environment.GetEnvironmentVariable(TelemetryClient.EnvironmentVariable);
    string mockFixture = "/tmp/htool-telemetry-mock.bin";
    string telemetryPath;
    bool usingMockFixture;
    if (!string.IsNullOrWhiteSpace(envFixture) && File.Exists(envFixture))
    {
        telemetryPath = envFixture;
        usingMockFixture = true;
    }
    else if (File.Exists(mockFixture))
    {
        telemetryPath = mockFixture;
        usingMockFixture = true;
    }
    else
    {
        telemetryPath = Path.Combine(tempRoot, "telemetry-fixture.bin");
        var fixture = new TelemetrySnapshot
        {
            Sequence = 12,
            Flags = 0x1 | 0x4, // running + job
            TimestampMicroseconds = 123456,
            Frame = 42,
            GameId = "eut2",
            TruckBrand = "FixtureBrand",
            TruckName = "FixtureTruck",
            Cargo = "cars",
            Placement = new Vector3D(1000, 50, -2000),
            HeadingTurns = 0.25f,
            SpeedMetersPerSecond = 22.2f,
            EngineRpm = 1400,
            Gear = 10,
            DisplayedGear = 10,
            FuelLiters = 300,
            FuelCapacityLiters = 400,
        };
        File.WriteAllBytes(telemetryPath, fixture.ToBytes());
        usingMockFixture = false;
    }
    Console.WriteLine($"telemetry fixture: {telemetryPath} (mock={usingMockFixture})");

    using (TelemetryClient client = TelemetryClient.OpenFile(telemetryPath))
    {
        TelemetrySnapshot snap = client.ReadSnapshot();
        Check("telemetry.magic-version", snap.Magic == TelemetryClient.Magic
            && snap.Version == TelemetryClient.ProtocolVersion);
        Check("telemetry.sequence-even", snap.Sequence % 2 == 0);
        Check("telemetry.truck", snap.TruckBrand.Length > 0 && snap.TruckName.Length > 0,
            $"{snap.TruckBrand}/{snap.TruckName}");
        Check("telemetry.speed", float.IsFinite(snap.SpeedMetersPerSecond)
            && Approx(snap.SpeedKilometersPerHour, snap.SpeedMetersPerSecond * 3.6, 1e-4));
        Check("telemetry.placement", double.IsFinite(snap.Placement.X)
            && double.IsFinite(snap.Placement.Y) && double.IsFinite(snap.Placement.Z));
        if (usingMockFixture && telemetryPath == mockFixture)
        {
            // Known mock-host values (see report): verify them exactly.
            Check("telemetry.mock-values", snap.GameId == "eut2"
                && snap.TruckBrand == "FixtureBrand" && snap.TruckName == "FixtureTruck"
                && Approx(snap.SpeedMetersPerSecond, 22.2, 1e-4)
                && snap.Placement.ApproxEquals(new Vector3D(1000, 50, -2000))
                && Approx(snap.HeadingDegrees, 90, 1e-4));
        }
        Check("telemetry.json", snap.ToJson().Contains("\"truckName\""));
    }

    // Serializer round-trip + validation failures.
    var synthetic = new TelemetrySnapshot
    {
        Sequence = 2, Flags = 0x3, GameId = "ats", TruckBrand = "B", TruckName = "T",
        Placement = new Vector3D(1.5, -2.5, 3.5), SpeedMetersPerSecond = 10,
        InputAxes = new float[] { 0.1f, -0.2f, 0.3f, 0f }, LastGameplayEvent = "job.delivered",
    };
    TelemetrySnapshot syntheticBack = TelemetryClient.Parse(synthetic.ToBytes());
    Check("telemetry.serialize-roundtrip", syntheticBack.IsRunning && syntheticBack.IsPaused
        && syntheticBack.Placement.ApproxEquals(synthetic.Placement)
        && syntheticBack.LastGameplayEvent == "job.delivered"
        && Approx(syntheticBack.InputAxes[1], -0.2, 1e-6));
    CheckThrows<TelemetryException>("telemetry.bad-magic-refused", () =>
    {
        byte[] bytes = synthetic.ToBytes();
        bytes[0] = 0;
        TelemetryClient.Parse(bytes);
    });
    CheckThrows<TelemetryException>("telemetry.odd-sequence-refused", () =>
        TelemetryClient.Parse((synthetic with { Sequence = 3 }).ToBytes()));

    // Env-file source through TryOpenDefault.
    string? previousEnv = Environment.GetEnvironmentVariable(TelemetryClient.EnvironmentVariable);
    try
    {
        Environment.SetEnvironmentVariable(TelemetryClient.EnvironmentVariable, telemetryPath);
        Check("telemetry.env-source", TelemetryClient.TryReadDefault(out TelemetrySnapshot? envSnap, out _)
            && envSnap is not null && envSnap.Magic == TelemetryClient.Magic);
        Environment.SetEnvironmentVariable(TelemetryClient.EnvironmentVariable,
            Path.Combine(tempRoot, "no-such-telemetry.bin"));
        Check("telemetry.absent-declared", !TelemetryClient.TryOpenDefault(out _, out string reason)
            && reason.Contains("does not exist"));
    }
    finally
    {
        Environment.SetEnvironmentVariable(TelemetryClient.EnvironmentVariable, previousEnv);
    }
}
finally
{
    try { Directory.Delete(tempRoot, recursive: true); } catch { /* best effort */ }
}

Console.WriteLine();
Console.WriteLine($"RESULT: {passed} passed, {failed} failed");
if (failures.Count > 0)
    Console.WriteLine("failures: " + string.Join(", ", failures));
return failed == 0 ? 0 : 1;
