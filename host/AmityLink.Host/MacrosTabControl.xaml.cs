using System.Collections.ObjectModel;
using System.Windows;
using System.Windows.Controls;

namespace AmityLink.Host;

/// <summary>
/// Редактор кнопок макросов планшета: добавление, правка и удаление шести записей.
/// Сохранение идёт через SettingsStore и рассылает определения планшетам (без запуска).
/// Макрос выполняется только явной кнопкой «Выполнить выбранный» или нажатием на планшете.
/// </summary>
public partial class MacrosTabControl : UserControl
{
    private readonly ObservableCollection<MacroDefinition> _draft = new();
    private HostCore? _core;
    private bool _suppressSelection;

    public MacrosTabControl()
    {
        InitializeComponent();
        MacrosList.ItemsSource = _draft;
        MacroIconBox.ItemsSource = MacroEditing.KnownIcons;
    }

    /// <summary>Привязка к хосту; вызывается из MainWindow после InitializeComponent.</summary>
    public void Attach(HostCore core)
    {
        if (_core != null) _core.SettingsReloaded -= OnSettingsReloaded;
        _core = core;
        _core.SettingsReloaded += OnSettingsReloaded;
        ReloadDraft();
    }

    private void OnSettingsReloaded()
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(OnSettingsReloaded));
            return;
        }

        ReloadDraft();
    }

    /// <summary>Загружает макросы из настроек в редактор (до шести кнопок планшета).</summary>
    private void ReloadDraft()
    {
        if (_core == null) return;

        _suppressSelection = true;
        try
        {
            _draft.Clear();
            var stored = _core.Settings.Current.Macros;
            var truncated = stored.Count > MacroEditing.MaxMacros;
            foreach (var macro in stored.Take(MacroEditing.MaxMacros))
            {
                _draft.Add(Clone(macro));
            }

            if (_draft.Count > 0)
            {
                MacrosList.SelectedIndex = 0;
                LoadEditorFromSelection();
            }
            else
            {
                ClearEditor();
            }

            var legacyNote = _draft
                .Where(macro => !MacroEditing.IsCanonicalId(macro.Id))
                .Select(macro => macro.Id)
                .ToList();

            var baseText = truncated
                ? $"в settings.json {stored.Count} кнопок — редактор показывает первые {MacroEditing.MaxMacros} (планшет принимает не больше)."
                : $"Кнопок: {_draft.Count}. Изменения применяются кнопкой «Сохранить изменения».";

            MacroStatusText.Text = legacyNote.Count == 0
                ? baseText
                : baseText + $" id «{string.Join("», «", legacyNote)}» не рассылается: планшет принимает числа 0..{MacroEditing.MaxId}.";
        }
        finally
        {
            _suppressSelection = false;
        }
    }

    private static MacroDefinition Clone(MacroDefinition macro) => new()
    {
        Id = macro.Id,
        Label = macro.Label,
        Icon = macro.Icon,
        Kind = macro.Kind,
        File = macro.File,
        Args = macro.Args,
    };

    // ----- Работа с выделением и полями -----

    private void MacrosList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_suppressSelection) return;
        LoadEditorFromSelection();
    }

    private void LoadEditorFromSelection()
    {
        if (MacrosList.SelectedItem is not MacroDefinition macro)
        {
            ClearEditor();
            return;
        }

        MacroIdBox.Text = macro.Id;
        MacroLabelBox.Text = macro.Label;
        SelectIcon(macro.Icon);
        MacroFileBox.Text = macro.File;
        MacroArgsBox.Text = macro.Args;
    }

    private void SelectIcon(string icon)
    {
        if (string.IsNullOrWhiteSpace(icon)) icon = "play";
        if (!MacroIconBox.Items.Contains(icon))
        {
            // Незнакомая legacy-иконка остаётся видимой и сохраняется как была.
            MacroIconBox.Items.Add(icon);
        }

        MacroIconBox.SelectedItem = icon;
    }

    private void ClearEditor()
    {
        MacroIdBox.Text = string.Empty;
        MacroLabelBox.Text = string.Empty;
        MacroIconBox.SelectedItem = "play";
        MacroFileBox.Text = string.Empty;
        MacroArgsBox.Text = string.Empty;
    }

    private void ApplyEditorToRow()
    {
        if (MacrosList.SelectedItem is not MacroDefinition macro) return;
        macro.Id = MacroIdBox.Text.Trim();
        macro.Label = MacroLabelBox.Text.Trim();
        macro.Icon = (MacroIconBox.SelectedItem as string) ?? "play";
        macro.Kind = MacroEditing.ProcessKind;
        macro.File = MacroFileBox.Text.Trim();
        macro.Args = MacroArgsBox.Text.Trim();
        RefreshRow(macro);
    }

    private void RefreshRow(MacroDefinition macro)
    {
        _suppressSelection = true;
        try
        {
            var index = _draft.IndexOf(macro);
            if (index >= 0)
            {
                _draft.RemoveAt(index);
                _draft.Insert(index, macro);
                MacrosList.SelectedItem = macro;
            }
        }
        finally
        {
            _suppressSelection = false;
        }
    }

    private void MarkDirty(string note)
    {
        MacroStatusText.Text = "Есть несохранённые изменения — " + note + " Нажмите «Сохранить изменения».";
    }

    // ----- Действия -----

    private void AddMacro_Click(object sender, RoutedEventArgs e)
    {
        if (_draft.Count >= MacroEditing.MaxMacros)
        {
            MacroStatusText.Text = $"На планшете только {MacroEditing.MaxMacros} кнопок — удалите лишнюю, чтобы добавить.";
            return;
        }

        var macro = new MacroDefinition
        {
            Id = MacroEditing.NextFreeId(_draft),
            Label = string.Empty,
            Icon = "play",
            Kind = MacroEditing.ProcessKind,
            File = string.Empty,
            Args = string.Empty,
        };
        _draft.Add(macro);
        _suppressSelection = true;
        try
        {
            MacrosList.SelectedItem = macro;
        }
        finally
        {
            _suppressSelection = false;
        }

        LoadEditorFromSelection();
        MacroStatusText.Text = "Добавлена кнопка. Укажите программу и подпись, затем «Сохранить изменения».";
    }

    private void DeleteMacro_Click(object sender, RoutedEventArgs e)
    {
        if (MacrosList.SelectedItem is not MacroDefinition macro) return;
        _suppressSelection = true;
        try
        {
            _draft.Remove(macro);
            MacrosList.SelectedIndex = _draft.Count == 0 ? -1 : 0;
        }
        finally
        {
            _suppressSelection = false;
        }

        LoadEditorFromSelection();
        MarkDirty($"кнопка «{macro.Id}» удалена из редактора.");
    }

    private void SaveMacros_Click(object sender, RoutedEventArgs e)
    {
        if (_core == null) return;

        ApplyEditorToRow();

        var error = _core.SaveMacros(_draft);
        if (error != null)
        {
            MacroStatusText.Text = "Не сохранено: " + error;
            return;
        }

        ReloadDraft();
        MacroStatusText.Text =
            $"Сохранено: {_core.Settings.Current.Macros.Count} кнопок. Определения разосланы планшетам (MACROS_BEGIN/MACRO_DEF/MACROS_END), ничего не запускалось.";
    }

    private async void RunMacro_Click(object sender, RoutedEventArgs e)
    {
        if (MacrosList.SelectedItem is not MacroDefinition selected) return;

        MacroStatusText.Text = $"выполняется «{(string.IsNullOrWhiteSpace(selected.Label) ? selected.Id : selected.Label)}»…";
        try
        {
            var result = await _core!.RunMacroAsync(selected.Id, CancellationToken.None);
            MacroStatusText.Text = (result.Ok ? "ok: " : "error: ") + result.Text;
        }
        catch (Exception ex)
        {
            MacroStatusText.Text = "error: " + ex.Message;
        }
    }

    private void ReloadSettings_Click(object sender, RoutedEventArgs e)
    {
        _core?.ReloadSettings();
        // OnSettingsReloaded перезагрузит список.
    }

    private void BrowseFile_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new Microsoft.Win32.OpenFileDialog
        {
            Title = "Программа для кнопки планшета",
            CheckFileExists = true,
            Filter = "Программы (*.exe;*.bat;*.cmd;*.com)|*.exe;*.bat;*.cmd;*.com|Все файлы (*.*)|*.*",
        };
        if (dialog.ShowDialog(Window.GetWindow(this)) != true) return;
        MacroFileBox.Text = dialog.FileName;
    }
}
