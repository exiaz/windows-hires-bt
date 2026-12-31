using System.Net.Http;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace WindowsHiResBt.Core;

public static class PictureSearch
{
    // Never use a friendly name as a query. It may include a person's name, a MAC or a serial.
    public static string? Model(string name)
    {
        if (name.Length > 100) return null;
        var match = Regex.Match(name, @"\b(?:WH|WF|WI)-(?:1000XM[1-9]|CH[0-9]{3,4}N?|C[0-9]{3,4}N?)\b",
            RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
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
            @"\b(?<brand>JBL Tune|JBL Live|JBL Wave|JBL Endurance|EDIFIER|Soundcore Liberty|Soundcore|Redmi Buds|QCY|HUAWEI FreeBuds|Sennheiser HD|Bose QuietComfort|AKG|Jabra Elite|ATH)[ -]?(?<code>[A-Z]{0,3}[0-9]{1,4}[A-Z]{0,3})\b",
            RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        if (!model.Success) return null;
        string brand = model.Groups["brand"].Value;
        return brand + (brand.Equals("ATH", StringComparison.OrdinalIgnoreCase) ? "-" : " ") +
            model.Groups["code"].Value.ToUpperInvariant();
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

    private static readonly Lazy<HttpClient> Client = new(() =>
    {
        var client = new HttpClient(new HttpClientHandler { AllowAutoRedirect = false, UseCookies = false })
        {
            Timeout = TimeSpan.FromSeconds(8),
            MaxResponseContentBufferSize = 1_048_576
        };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("WindowsHiResBt/1.0 (Bluetooth device pictures)");
        return client;
    });

    public static async Task<(byte[] Bytes, string Source)?> FindAsync(string model, CancellationToken token)
    {
        string url = "https://commons.wikimedia.org/w/api.php?action=query&format=json&formatversion=2" +
            "&generator=allimages&gaiprefix=" + Uri.EscapeDataString(model) +
            "&gailimit=8&prop=imageinfo&iiprop=url%7Cmime&iiurlwidth=448";
        using var doc = JsonDocument.Parse(await Client.Value.GetByteArrayAsync(url, token).ConfigureAwait(false));
        if (doc.RootElement.TryGetProperty("error", out _)) throw new HttpRequestException("Image service unavailable.");
        if (!doc.RootElement.TryGetProperty("query", out var query)) return null;
        foreach (var page in query.GetProperty("pages").EnumerateArray())
        {
            string? title = page.GetProperty("title").GetString();
            if (title is null || !title.StartsWith("File:" + model, StringComparison.OrdinalIgnoreCase) ||
                title.Length <= "File:".Length + model.Length || char.IsLetterOrDigit(title["File:".Length + model.Length]) ||
                Regex.IsMatch(title, @"\b(logo|wordmark|case|box|manual|charger|packaging)\b", RegexOptions.IgnoreCase) ||
                !page.TryGetProperty("imageinfo", out var info) || info.GetArrayLength() == 0) continue;
            var file = info[0];
            if (file.GetProperty("mime").GetString() is not ("image/jpeg" or "image/png") ||
                !file.TryGetProperty("thumburl", out var thumb) ||
                !Uri.TryCreate(thumb.GetString(), UriKind.Absolute, out var uri) ||
                uri.Scheme != Uri.UriSchemeHttps || !uri.IsDefaultPort || uri.UserInfo.Length != 0 ||
                uri.Host is not ("thumb.wikimedia.org" or "upload.wikimedia.org") ||
                !uri.AbsolutePath.StartsWith("/wikipedia/commons/thumb/", StringComparison.Ordinal)) continue;

            var bytes = await Client.Value.GetByteArrayAsync(uri, token).ConfigureAwait(false);
            return (bytes, "https://commons.wikimedia.org/wiki/File:" + Uri.EscapeDataString(title[5..]));
        }
        return null;
    }
}
