using System.Globalization;
using System.Net;
using System.Text.Json;
using System.Text.Json.Serialization;
using Avalonia.Input;

using static Ps3Remote.UiText;

namespace Ps3Remote;

public sealed record PairingProfile(string Host, int Port, string ConsoleMac, string DeviceId,
                                    string PairingKey, string DeviceMac, string Nickname, string Platform)
{
    public static bool IsAddress(string host) =>
        IPAddress.TryParse(host, out var ip) && ip.AddressFamily == System.Net.Sockets.AddressFamily.InterNetwork
        && ip.ToString() == host;

    public bool IsValid => (Host.Length == 0 || IsAddress(Host)) && Port is >= 1 and <= 65535
        && IsHex(DeviceId, 32) && IsHex(PairingKey, 32) && IsHex(DeviceMac, 12)
        && (ConsoleMac.Length == 0 || IsHex(ConsoleMac, 12)) && Nickname.Length <= 128
        && Platform is "VITA" or "PSP" or "PC";

    private static string Compact(string text) => text.Replace(":", "").Replace("-", "").Replace(" ", "");
    private static bool IsHex(string text, int size)
    {
        var value = Compact(text);
        return value.Length == size && value.All(Uri.IsHexDigit);
    }

    internal static (PairingProfile Profile, StreamOptions Stream) Import(string text)
    {
        var values = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (string line in text.Split('\n'))
        {
            var entry = line.Trim();
            int separator = entry.IndexOf('=');
            if (separator > 0 && entry[0] is not ('#' or ';'))
                values[entry[..separator].Trim()] = entry[(separator + 1)..].Trim();
        }

        string Value(string key, string fallback = "") => values.GetValueOrDefault(key, fallback);
        var host = Value("host");
        if (!int.TryParse(Value("port", "9293"), NumberStyles.None, CultureInfo.InvariantCulture, out int port))
            throw new FormatException(T("InvalidProfilePort"));
        var profile = new PairingProfile(IsAddress(host) ? host : "", port, Compact(Value("ps3_mac")),
            Compact(Value("psp_id")), Compact(Value("pkey")), Compact(Value("psp_mac")),
            Value("nickname", "PSP"), Value("platform", "VITA").ToUpperInvariant());
        if (!profile.IsValid)
            throw new FormatException(T("IncompleteProfile"));

        var options = new StreamOptions();
        string resolution = Value("resolution", options.Resolution);
        if (StreamOptions.Resolutions.Contains(resolution)) options = options with { Resolution = resolution };
        if (int.TryParse(Value("bitrate"), out var bitrate) && bitrate is >= 0 and <= 1024000)
            options = options with { Bitrate = bitrate };
        if (double.TryParse(Value("stream_delay"), NumberStyles.Float, CultureInfo.InvariantCulture, out var delay)
            && delay is >= 0 and <= 10) options = options with { Delay = delay };
        if (double.TryParse(Value("refresh"), NumberStyles.Float, CultureInfo.InvariantCulture, out var refresh)
            && refresh is >= 0 and <= 3600) options = options with { Refresh = refresh };
        return (profile, options);
    }
}

public sealed record StreamOptions(string Resolution = "852x480", int Bitrate = 768000, bool Audio = true,
                                   double DeadZone = 0.15, double Delay = 1.5, double Refresh = 0)
{
    internal static readonly string[] Resolutions = ["852x480", "480x272", "432x240", "320x240"];
}

public sealed class Preferences
{
    public UiLanguage Language { get; set; }
    public PairingProfile? Console { get; set; }
    public StreamOptions Stream { get; set; } = new();
    public Dictionary<PhysicalKey, PsButton> Keys { get; set; } = InputBindings.DefaultKeys();
    public Dictionary<GameButton, PsButton> Gamepad { get; set; } = InputBindings.DefaultGamepad();
}

[JsonSerializable(typeof(Preferences))]
internal partial class PreferencesJson : JsonSerializerContext;

internal sealed class PreferenceStore(string directory)
{
    private string PathName => Path.Combine(directory, "settings.json");

    public Preferences Load()
    {
        if (!File.Exists(PathName)) return new Preferences();
        using var file = File.OpenRead(PathName);
        var data = JsonSerializer.Deserialize(file, PreferencesJson.Default.Preferences)
            ?? throw new FormatException(T("EmptyPreferences"));
        if (!Enum.IsDefined(data.Language) || data.Stream == null || data.Keys == null || data.Gamepad == null ||
            data.Console is { IsValid: false } || !StreamOptions.Resolutions.Contains(data.Stream.Resolution) ||
            data.Stream.Bitrate is < 0 or > 1024000 || data.Stream.DeadZone is < 0 or > 0.5 ||
            data.Stream.Delay is < 0 or > 10 || data.Stream.Refresh is < 0 or > 3600 ||
            data.Keys.Keys.Any(key => !Enum.IsDefined(key)) || data.Gamepad.Keys.Any(button => !Enum.IsDefined(button)) ||
            data.Keys.Values.Concat(data.Gamepad.Values).Any(button => !Enum.IsDefined(button)))
            throw new FormatException(T("InvalidPreferences"));
        return data;
    }

    public void Save(Preferences preferences)
    {
        Directory.CreateDirectory(directory);
        var temp = Path.Combine(directory, $".{Guid.NewGuid():N}.tmp");
        try
        {
            var options = new FileStreamOptions { Mode = FileMode.CreateNew, Access = FileAccess.Write };
            if (!OperatingSystem.IsWindows())
                options.UnixCreateMode = UnixFileMode.UserRead | UnixFileMode.UserWrite;
            using (var file = new FileStream(temp, options))
                JsonSerializer.Serialize(file, preferences, PreferencesJson.Default.Preferences);
            File.Move(temp, PathName, true);
        }
        finally
        {
            if (File.Exists(temp)) File.Delete(temp);
        }
    }
}
