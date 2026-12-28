using System.Globalization;
using System.Resources;

namespace Ps3Remote;

public enum UiLanguage { System, English, Russian }

public static class UiText
{
    private static readonly ResourceManager English = new("Ps3Remote.Resources.Strings", typeof(UiText).Assembly);
    private static readonly ResourceManager Russian = new("Ps3Remote.Resources.StringsRussian", typeof(UiText).Assembly);
    private static ResourceManager _active = English;

    internal static void UseLanguage(UiLanguage language)
    {
        _active = (language == UiLanguage.System ? SystemLanguage() : language) == UiLanguage.Russian
            ? Russian
            : English;
    }

    private static UiLanguage SystemLanguage()
    {
        var locale = CultureInfo.CurrentUICulture.Name;
        if (locale.Length == 0)
        {
            // Invariant .NET installations can still choose a catalog using the process locale.
            locale = new[] { "LC_ALL", "LC_MESSAGES", "LANG" }
                .Select(Environment.GetEnvironmentVariable)
                .FirstOrDefault(value => !string.IsNullOrWhiteSpace(value)) ?? "";
        }
        var language = locale.Split('-', '_', '.', '@')[0];
        return language.Equals("ru", StringComparison.OrdinalIgnoreCase) ? UiLanguage.Russian : UiLanguage.English;
    }

    public static string T(string key, params object[] arguments)
    {
        var format = _active.GetString(key, CultureInfo.InvariantCulture) ?? key;
        return arguments.Length == 0 ? format : string.Format(CultureInfo.CurrentCulture, format, arguments);
    }
}
