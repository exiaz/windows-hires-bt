using System.Text.Json;

namespace WindowsHiResBt.Core;

/// <summary>One settings file. A file that is not valid stays on the disk under another name.</summary>
public sealed class JsonFile<T>(string path, Func<T, bool> valid) where T : class
{
    private static readonly JsonSerializerOptions Options = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        WriteIndented = true,
        Converters = { new System.Text.Json.Serialization.JsonStringEnumConverter() },
        DefaultIgnoreCondition = System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull,
    };

    public bool Damaged { get; private set; }

    public T? Load()
    {
        Damaged = false;
        try
        {
            if (!File.Exists(path)) return null;
            if (new FileInfo(path).Length <= 1024 * 1024 &&
                JsonSerializer.Deserialize<T>(File.ReadAllText(path), Options) is { } value && valid(value)) return value;
        }
        catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException or NotSupportedException) { }
        Damaged = true;
        return null;
    }

    public bool Save(T value)
    {
        string temp = path + ".tmp";
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            if (Damaged && File.Exists(path)) File.Move(path, $"{path}.{DateTime.Now:yyyyMMddHHmmss}.invalid", true);
            File.WriteAllText(temp, JsonSerializer.Serialize(value, Options));
            File.Move(temp, path, true);
            Damaged = false;
            return true;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return false; }
    }
}
