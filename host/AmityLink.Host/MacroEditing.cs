using System.Globalization;

namespace AmityLink.Host;

/// <summary>
/// Проверка и нормализация списка макросов для редактора «Макросы».
/// Чистый класс без WPF и сети: используется окном хоста, HostCore и тестами.
/// Планшет показывает шесть кнопок (AMITY_MAX_MACROS = 6), поэтому список
/// ограничен; существующие id и записи сохраняются как есть.
/// </summary>
public static class MacroEditing
{
    /// <summary>Число кнопок макросов на планшете.</summary>
    public const int MaxMacros = 6;

    /// <summary>Имена иконок клиента в порядке render.cpp: play — значение по умолчанию.</summary>
    public static readonly string[] KnownIcons = { "play", "browser", "music", "term", "light", "lock" };

    /// <summary>Единственный поддерживаемый хостом тип макроса.</summary>
    public const string ProcessKind = "process";

    /// <summary>Старший id, который планшет принимает в MACRO_DEF (0..99999).</summary>
    public const int MaxId = 99999;

    /// <summary>
    /// Канонический id планшета: десятичное число 0..99999 без ведущих нулей, знака
    /// и пробелов. Планшет читает id через parse_num и отвечает на нажатие кнопки
    /// каноническим десятичным «MACRO|id», поэтому только такой id хост может
    /// сопоставить с нажатием («abc» не проходит, «001» превращается в «1» и кнопка
    /// становится неактивной).
    /// </summary>
    public static bool IsCanonicalId(string? id)
    {
        if (string.IsNullOrWhiteSpace(id)) return false;
        var text = id.Trim();
        if (text != id) return false;
        if (!int.TryParse(text, NumberStyles.None, CultureInfo.InvariantCulture, out var value))
        {
            return false;
        }

        if (value < 0 || value > MaxId) return false;
        return value.ToString(CultureInfo.InvariantCulture) == text;
    }

    /// <summary>
    /// Проверяет id списка с учётом legacy: каждый id должен быть каноническим ИЛИ
    /// уже присутствовать в settings.json. Не тронутые legacy-записи (нечисловые id)
    /// сохраняются как есть, но в эфир планшетам не уходят. Возвращает текст первой
    /// ошибки или null.
    /// </summary>
    public static string? ValidateIds(IReadOnlyList<MacroDefinition> macros, IEnumerable<string> legacyIds)
    {
        var legacy = new HashSet<string>(
            legacyIds.Select(id => (id ?? string.Empty).Trim()),
            StringComparer.Ordinal);

        foreach (var macro in macros)
        {
            var id = (macro.Id ?? string.Empty).Trim();
            if (IsCanonicalId(id)) continue;
            if (legacy.Contains(id)) continue;
            return $"id «{id}» не годится для планшета: нужен номер 0..{MaxId} без ведущих нулей, знака и пробелов";
        }

        return null;
    }

    /// <summary>
    /// Проверяет список целиком. Возвращает текст первой ошибки или null, если всё в порядке.
    /// Ошибки блокируют сохранение; несуществующий файл при проверке не считается ошибкой —
    /// макрос может указывать на имя из PATH или ещё не установленную программу.
    /// </summary>
    public static string? Validate(IReadOnlyList<MacroDefinition> macros)
    {
        if (macros.Count > MaxMacros)
        {
            return $"на планшете {MaxMacros} кнопок, сейчас {macros.Count} — удалите лишние";
        }

        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var macro in macros)
        {
            var id = (macro.Id ?? string.Empty).Trim();
            if (id.Length == 0) return "у макроса пустой id";
            if (!seen.Add(id)) return $"id «{id}» повторяется";

            var kind = (macro.Kind ?? string.Empty).Trim();
            if (kind.Length > 0 && !kind.Equals(ProcessKind, StringComparison.OrdinalIgnoreCase))
            {
                return $"тип «{kind}» не поддерживается (только {ProcessKind})";
            }

            if (string.IsNullOrWhiteSpace(macro.File))
            {
                return $"у макроса «{id}» не указан файл программы";
            }
        }

        return null;
    }

    /// <summary>
    /// Приводит список к виду для settings.json: обрезает поля, подставляет значения
    /// по умолчанию, убирает дубликаты id. Существующие id, подписи и legacy-поля
    /// (неизвестная иконка, аргументы) сохраняются без переименования.
    /// </summary>
    public static List<MacroDefinition> Normalize(IReadOnlyList<MacroDefinition> macros)
    {
        var result = new List<MacroDefinition>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var macro in macros)
        {
            var id = (macro.Id ?? string.Empty).Trim();
            if (id.Length == 0 || !seen.Add(id)) continue;

            result.Add(new MacroDefinition
            {
                Id = id,
                Label = (macro.Label ?? string.Empty).Trim(),
                Icon = string.IsNullOrWhiteSpace(macro.Icon) ? "play" : macro.Icon.Trim(),
                Kind = string.IsNullOrWhiteSpace(macro.Kind) ? ProcessKind : macro.Kind.Trim(),
                File = (macro.File ?? string.Empty).Trim(),
                Args = (macro.Args ?? string.Empty).Trim(),
            });
        }

        return result;
    }

    /// <summary>Следующий свободный числовой id (сначала 1..MaxMacros, затем за пределами).</summary>
    public static string NextFreeId(IEnumerable<MacroDefinition> macros)
    {
        var used = new HashSet<int>(macros
            .Select(macro => int.TryParse(macro.Id, NumberStyles.Integer, CultureInfo.InvariantCulture, out var value) ? value : 0)
            .Where(value => value > 0));

        for (var i = 1; i <= MaxMacros; i++)
        {
            if (!used.Contains(i)) return i.ToString(CultureInfo.InvariantCulture);
        }

        var next = used.Count == 0 ? 1 : used.Max() + 1;
        return next.ToString(CultureInfo.InvariantCulture);
    }
}
