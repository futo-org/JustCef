using JustCef.Tests.Infrastructure;
using Xunit;

namespace JustCef.Tests.Fake;

[Trait("Category", "Fake")]
public class TransparencyTests
{
    [Fact]
    public Task TransparentCreateRemainsDistinctFromOrdinaryCreate() => TestUtil.RunScenario(async () =>
    {
        await using var harness = await FakeNativeHarness.StartAsync();
        var options = new WindowCreateOptions
        {
            Url = "https://app/",
            MinimumWidth = 320,
            MinimumHeight = 240,
            Frameless = true,
        };
        var opaque = await harness.Process.CreateWindowAsync(options);
        var transparent = await harness.Process.CreateWindowAsync(options with { Transparent = true });
        await transparent.NavigateAsync("https://app/next");
        var windows = (await harness.StateAsync())["windows"]!.AsArray();
        Assert.False((bool)windows.Single(w => (int)w!["id"]! == opaque.Identifier)!["transparent"]!);
        Assert.True((bool)windows.Single(w => (int)w!["id"]! == transparent.Identifier)!["transparent"]!);
        Assert.Equal(0, await harness.ViolationsAsync());
    }, TimeSpan.FromSeconds(60));
}
