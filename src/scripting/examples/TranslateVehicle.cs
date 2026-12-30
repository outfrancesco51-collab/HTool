// Example user script: translate a vehicle/accessory def file to typed DTOs + JSON.
// Run:  HTool.ScriptHost run examples/TranslateVehicle.cs --allow <folder> -- <file.sii> [out.json]
using HTool.Scripting;

var ctx = ScriptContext.FromEnvironment();
if (args.Length < 1)
{
    Console.Error.WriteLine("usage: TranslateVehicle.cs -- <file.sii> [out.json]");
    return 2;
}

string siiPath = ctx.ResolveAllowedPath(args[0]);
SiiDocument doc = SiiDocument.ParseFile(siiPath);
IReadOnlyList<DefObject> objects = DefTranslator.Translate(doc);

foreach (DefObject obj in objects)
{
    switch (obj)
    {
        case VehicleDef vehicle:
            Console.WriteLine($"vehicle {vehicle.UnitName} brand={vehicle.Brand} model={vehicle.Model}");
            Console.WriteLine($"  data_path={vehicle.DataPath}");
            Console.WriteLine($"  accessories=[{string.Join(", ", vehicle.Accessories)}]");
            break;
        case AccessoryDef accessory:
            Console.WriteLine($"accessory {accessory.UnitName} price={accessory.Price} unlock={accessory.Unlock} icon={accessory.Icon}");
            break;
        default:
            Console.WriteLine($"{DefTranslator.CategoryOf(obj.ClassName)} {obj.ClassName} : {obj.UnitName}");
            break;
    }
    if (obj.UnknownAttributes.Count > 0)
        Console.WriteLine($"  unknown attributes preserved: {string.Join(", ", obj.UnknownAttributes.Select(a => a.Name))}");
}

string json = DefTranslator.ToJson(objects);
if (args.Length >= 2)
{
    ctx.WriteText(args[1], json);
    ctx.Log($"JSON written to {args[1]}");
}
else
{
    Console.WriteLine(json);
}
return 0;
