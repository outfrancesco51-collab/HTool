// Example user script: list a .scs archive.
// Run:  HTool.ScriptHost run examples/ListScs.cs --allow <folder> -- <archive.scs>
// ZIP .scs is read natively; HashFS .scs needs an external extractor
// (scs-extract / Extractor / scs_packer on PATH), see ../README.md.
using HTool.Scripting;

var ctx = ScriptContext.FromEnvironment();
if (args.Length < 1)
{
    Console.Error.WriteLine("usage: ListScs.cs -- <archive.scs>");
    return 2;
}

string archivePath = ctx.ResolveAllowedPath(args[0]);
ctx.Log($"opening {archivePath} (detected: {ScsArchive.DetectKind(archivePath)})");

using ScsArchive archive = ScsArchive.Open(archivePath);
Console.WriteLine($"{archive.ArchivePath}");
Console.WriteLine($"kind={archive.Kind} sha256={archive.Sha256}");
foreach (ScsEntry entry in archive.Entries.Where(e => !e.IsDirectory))
    Console.WriteLine($"{entry.Size,12}  {entry.Path}");
Console.WriteLine($"total files: {archive.Entries.Count(e => !e.IsDirectory)}");
return 0;
