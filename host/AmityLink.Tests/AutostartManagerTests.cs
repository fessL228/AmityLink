using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Проверки автозапуска: только формат командной строки и сухой прогон.
/// Реестр пользователя тестами не изменяется.
/// </summary>
public class AutostartManagerTests
{
    [Fact]
    public void CommandLine_quotes_exe_path_and_appends_autostart_marker()
    {
        var path = AutostartManager.ProcessPath;
        Assert.False(string.IsNullOrWhiteSpace(path));

        var line = AutostartManager.CommandLine;
        Assert.Equal("\"" + path + "\" " + AutostartManager.AutostartArg, line);
        Assert.StartsWith("\"", line);
        Assert.EndsWith(AutostartManager.AutostartArg, line);
    }

    [Fact]
    public void DryRun_Enable_and_Disable_report_success_without_writing_registry()
    {
        var previous = AutostartManager.DryRun;
        try
        {
            AutostartManager.DryRun = true;

            Assert.True(AutostartManager.Enable(out var enableMessage));
            Assert.Contains("сухой прогон", enableMessage, StringComparison.OrdinalIgnoreCase);
            Assert.Contains(AutostartManager.CommandLine, enableMessage);

            Assert.True(AutostartManager.Disable(out var disableMessage));
            Assert.Contains("сухой прогон", disableMessage, StringComparison.OrdinalIgnoreCase);
        }
        finally
        {
            AutostartManager.DryRun = previous;
        }
    }

    [Fact]
    public void DryRun_does_not_change_registered_state()
    {
        var previous = AutostartManager.DryRun;
        try
        {
            AutostartManager.DryRun = true;
            var before = AutostartManager.IsEnabled();
            Assert.True(AutostartManager.Enable(out _));
            Assert.True(AutostartManager.Disable(out _));
            Assert.Equal(before, AutostartManager.IsEnabled());
        }
        finally
        {
            AutostartManager.DryRun = previous;
        }
    }
}
