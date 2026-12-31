using System.Net.Http;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace WindowsHiResBt.Core;

public static class PictureSearch
{
    private const RegexOptions Options = RegexOptions.IgnoreCase | RegexOptions.CultureInvariant;

    // Never use a friendly name as a query. It may include a person's name, a MAC or a serial.
    public static string? Model(string name)
    {
        if (name.Length > 100) return null;
        // Windows shows some Samsung earbuds as "Buds3 FE", without the word Galaxy.
        name = Regex.Replace(name, @"(?<!Galaxy )\bBuds(?=[2-9]\b)", "Galaxy Buds", Options);
        var match = Regex.Match(name, @"\b(?:(?:WH|WF|WI)-(?:1000XM[1-9]|CH[0-9]{3,4}N?|C[0-9]{3,4}N?)|SRS-X[A-Z]{1,2}[0-9]{1,3})\b", Options);
        if (match.Success) return "Sony " + match.Value.ToUpperInvariant();
        foreach (string family in Families)
        {
            int index = name.IndexOf(family, StringComparison.OrdinalIgnoreCase);
            if (index < 0 || (index > 0 && char.IsLetterOrDigit(name[index - 1]))) continue;
            int end = index + family.Length;
            if (end == name.Length || !char.IsLetterOrDigit(name[end])) return family;
            return null;
        }

        var model = Regex.Match(name,
            @"\b(?<brand>JBL (?:Tune|Live|Wave|Endurance|Flip|Charge|Quantum)|EDIFIER|Soundcore Liberty|Soundcore|Redmi Buds|QCY|HUAWEI FreeBuds|Sennheiser HD|Bose QuietComfort|AKG|Jabra Elite|FiiO|Shure|ATH)[ -]?(?<code>[A-Z]{0,3}[0-9]{1,4}[A-Z]{0,3})\b",
            Options);
        if (!model.Success) return null;
        string brand = model.Groups["brand"].Value;
        return brand + (brand.Equals("ATH", StringComparison.OrdinalIgnoreCase) ? "-" : " ") +
            model.Groups["code"].Value.ToUpperInvariant();
    }

    // Only for the product name that a USB device reports. The owner cannot change that name, so it holds no
    // personal text. This removes the words for the type of device and keeps the words for the model.
    public static string? Product(string name)
    {
        if (Model(name) is { } model) return model;
        if (name.Length > 100 || Regex.IsMatch(name, @"[\\&_]|[0-9A-F]{8,}|(?:[0-9A-F]{2}[:-]){5}", Options)) return null;
        string words = Regex.Replace(name, @"^\d+- ?|\([^)]*\)|[®™]", " ");
        words = Regex.Replace(words, @"(?<!\S)(?:HD Pro Webcam|High Definition|USB|PnP|Audio|Sound|Device|Microphones?|Mic|Headsets?|Headphones?|Earphones?|" +
            @"Speakers?|Stereo|Gaming|Webcam|Hi-Res|Interface|Digital|Analog|Card|Output|Input|Streaming|Wireless|Array|Generic|Realtek|C-Media|" +
            @"Conexant|Cirrus|Senary|Synaptics|Qualcomm|Intel|AMD|NVIDIA)(?!\S)", " ", Options);
        words = Regex.Replace(words, @"\s+", " ").Trim();
        // These devices report the model without the brand.
        if (Regex.IsMatch(words, @"^Yeti\b", Options)) words = "Blue " + words;
        if (Regex.IsMatch(words, @"^C9\d\d", Options)) words = "Logitech " + words;
        return words.Any(char.IsLetter) && words.Length >= (words.Contains(' ') ? 4 : 6) ? words : null;
    }

    private static readonly string[] Families =
    [
        "Galaxy Buds3 FE", "Galaxy Buds3 Pro", "Galaxy Buds3", "Galaxy Buds2 Pro", "Galaxy Buds2",
        "Galaxy Buds Pro", "Galaxy Buds Live", "Galaxy Buds FE", "Galaxy Buds",
        "AirPods Pro 3", "AirPods Pro 2", "AirPods Pro", "AirPods Max", "AirPods 4", "AirPods 3", "AirPods",
        "Beats Studio Buds Plus", "Beats Studio Buds", "Beats Studio Pro", "Beats Fit Pro",
        "Bose QuietComfort Ultra Earbuds", "Bose QuietComfort Ultra", "Bose QuietComfort Earbuds II", "Bose QC35", "Bose QC45",
        "Sennheiser Momentum 4", "Momentum 4", "Nothing Ear", "WH950NB Pro", "WH950NB"
    ];

    // True when the title names this model. A word that can name another product or version is not a match:
    // "Logitech G Pro X Superlight" is a mouse, "Galaxy Buds2 Pro" is not "Galaxy Buds2".
    public static bool Matches(string title, string model)
    {
        var parts = Regex.Matches(Plain(model), @"\p{L}+|\p{N}+").Select(m => m.Value).ToArray();
        return parts.Length > 0 && Regex.IsMatch(Plain(title),
            @"(?<![\p{L}\p{N}])" + string.Join(@"[^\p{L}\p{N}]*", parts) +
            @"(?:\s*\([^)]*\)|[ _-]+(?:USB|microphone|mic|headphones?|headset|earphones?|earbuds?|speaker|audio interface|webcam|" +
            @"front|side|top|view|black|white|silver|gr[ae]y|blue|red)(?![\p{L}\p{N}]))*(?:[ _-]+\d{2,})?(?:\.\w{3,4})?$", Options);
    }

    private static string Plain(string text) => text.Replace('Ø', 'O').Replace('ø', 'o');

    private static readonly Lazy<HttpClient> Client = new(() =>
    {
        var client = new HttpClient(new HttpClientHandler { AllowAutoRedirect = false, UseCookies = false })
        {
            Timeout = TimeSpan.FromSeconds(8),
            MaxResponseContentBufferSize = 1_048_576
        };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("AudioDevicePictures/1.0");
        return client;
    });

    public static bool IsSource(string link) =>
        link.StartsWith("https://www.ifixit.com/Device/", StringComparison.Ordinal) ||
        link.StartsWith("https://commons.wikimedia.org/wiki/File:", StringComparison.Ordinal);

    public static async Task<(byte[] Bytes, string Source)?> FindAsync(string model, CancellationToken token)
    {
        Exception? failed = null;
        foreach (var source in new[] { FindIfixitAsync, FindCommonsAsync })
        {
            try
            {
                if (await source(model, token).ConfigureAwait(false) is { } found) return found;
            }
            catch (Exception e) when (!token.IsCancellationRequested) { failed = e; }
        }
        // "No picture" is only true when both services answered.
        if (failed is not null) throw new HttpRequestException("Image service unavailable.", failed);
        return null;
    }

    private static async Task<(byte[] Bytes, string Source)?> FindIfixitAsync(string model, CancellationToken token)
    {
        string url = "https://www.ifixit.com/api/2.0/search/" + Uri.EscapeDataString(model) + "?filter=category&limit=10";
        using var doc = JsonDocument.Parse(await Client.Value.GetByteArrayAsync(url, token).ConfigureAwait(false));
        foreach (var item in doc.RootElement.GetProperty("results").EnumerateArray()
            .Where(r => Matches(Text(r, "title"), model)).OrderBy(r => Text(r, "title").Length))
        {
            if (!item.TryGetProperty("image", out var image) || image.ValueKind != JsonValueKind.Object ||
                !IsSource(Text(item, "url")) ||
                Allowed(Text(image, "medium"), "/igi/", "guide-images.cdn.ifixit.com") is not { } uri) continue;
            return (await Client.Value.GetByteArrayAsync(uri, token).ConfigureAwait(false), Text(item, "url"));
        }
        return null;
    }

    private static async Task<(byte[] Bytes, string Source)?> FindCommonsAsync(string model, CancellationToken token)
    {
        string url = "https://commons.wikimedia.org/w/api.php?action=query&format=json&formatversion=2" +
            "&generator=search&gsrnamespace=6&gsrlimit=20&gsrsearch=" +
            Uri.EscapeDataString($"intitle:\"{model.Replace("\"", "")}\" filetype:bitmap") +
            "&prop=imageinfo&iiprop=url%7Cmime&iiurlwidth=448";
        using var doc = JsonDocument.Parse(await Client.Value.GetByteArrayAsync(url, token).ConfigureAwait(false));
        if (doc.RootElement.TryGetProperty("error", out _)) throw new HttpRequestException("Image service unavailable.");
        if (!doc.RootElement.TryGetProperty("query", out var query)) return null;
        foreach (var page in query.GetProperty("pages").EnumerateArray()
            .Where(p => Matches(Text(p, "title"), model)).OrderBy(p => Text(p, "title").Length))
        {
            string title = Text(page, "title");
            if (!title.StartsWith("File:", StringComparison.Ordinal) ||
                // A title that lists more than one product does not show only this device.
                Regex.IsMatch(title, @",|\b(and|with|vs|logo|wordmark|case|box|manual|charger|packaging)\b", Options) ||
                !page.TryGetProperty("imageinfo", out var info) || info.GetArrayLength() == 0 ||
                Text(info[0], "mime") is not ("image/jpeg" or "image/png") ||
                Allowed(Text(info[0], "thumburl"), "/wikipedia/commons/thumb/", "thumb.wikimedia.org", "upload.wikimedia.org") is not { } uri) continue;
            return (await Client.Value.GetByteArrayAsync(uri, token).ConfigureAwait(false),
                "https://commons.wikimedia.org/wiki/File:" + Uri.EscapeDataString(title[5..]));
        }
        return null;
    }

    private static string Text(JsonElement item, string name) =>
        item.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.String ? value.GetString()! : "";

    private static Uri? Allowed(string link, string path, params string[] hosts) =>
        Uri.TryCreate(link, UriKind.Absolute, out var uri) && uri.Scheme == Uri.UriSchemeHttps && uri.IsDefaultPort &&
        uri.UserInfo.Length == 0 && hosts.Contains(uri.Host) && uri.AbsolutePath.StartsWith(path, StringComparison.Ordinal) ? uri : null;
}
