using System.Globalization;
using System.Resources;

namespace Ps3Remote;

public enum UiLanguage { System, English, Russian }

public static class UiText
{
    private static readonly ResourceManager Resources = new("Ps3Remote.Resources.Strings", typeof(UiText).Assembly);
    private static CultureInfo _culture = CultureInfo.CurrentUICulture;

    internal static void UseLanguage(UiLanguage language)
    {
        _culture = language switch
        {
            UiLanguage.English => CultureInfo.GetCultureInfo("en"),
            UiLanguage.Russian => CultureInfo.GetCultureInfo("ru"),
            _ => CultureInfo.CurrentUICulture
        };
    }

    public static string T(string key, params object[] arguments)
    {
        var culture = _culture;
        var format = Resources.GetString(key, culture) ?? key;
        return arguments.Length == 0 ? format : string.Format(culture, format, arguments);
    }
}
