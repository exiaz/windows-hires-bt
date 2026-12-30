using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using Microsoft.NET.HostModel.Bundle;

if (args.Length < 3)
{
    Console.Error.WriteLine("Usage: WhbtBundler <hostExeName> <sourcePublishDir> <outputDir> [sdkDir]");
    return 1;
}

string hostExeName = args[0];
string srcDir = Path.GetFullPath(args[1]);
string outDir = Path.GetFullPath(args[2]);
string? sdkDir = args.Length >= 4 ? args[3] : null;

if (!string.IsNullOrWhiteSpace(sdkDir))
{
    AssemblyLoadContext.Default.Resolving += (_, name) =>
    {
        string candidate = Path.Combine(sdkDir, $"{name.Name}.dll");
        return File.Exists(candidate) ? AssemblyLoadContext.Default.LoadFromAssemblyPath(candidate) : null;
    };
}

return RunBundle(hostExeName, srcDir, outDir);

[MethodImpl(MethodImplOptions.NoInlining)]
static int RunBundle(string hostExeName, string srcDir, string outDir)
{
    Directory.CreateDirectory(outDir);
    var specs = new List<FileSpec>();
    foreach (string file in Directory.EnumerateFiles(srcDir, "*", SearchOption.AllDirectories))
    {
        string ext = Path.GetExtension(file);
        if (ext.Equals(".pdb", StringComparison.OrdinalIgnoreCase)) continue;
        string rel = Path.GetRelativePath(srcDir, file).Replace('\\', '/');
        specs.Add(new FileSpec(file, rel));
    }

    var bundler = new Bundler(
        hostExeName,
        outDir,
        BundleOptions.None, // A framework-dependent app cannot read compressed files and stops at startup (E_FAIL).
        OSPlatform.Windows,
        Architecture.X64,
        new Version(10, 0),
        false,
        null,
        true);

    string resultPath = bundler.GenerateBundle(specs);
    Console.WriteLine($"Bundled single-file executable: {resultPath} ({new FileInfo(resultPath).Length:N0} bytes)");
    return 0;
}
