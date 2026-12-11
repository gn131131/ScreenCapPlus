namespace ScreenCapPlus;

static class AppIcon
{
    public static Icon Create()
    {
        var path = Path.Combine(AppContext.BaseDirectory, "Assets", "app.ico");
        if (File.Exists(path))
            return new Icon(path);

        // Fallback if the ico wasn't copied beside the exe.
        using var stream = typeof(AppIcon).Assembly.GetManifestResourceStream("ScreenCapPlus.Assets.app.ico");
        if (stream is not null)
            return new Icon(stream);

        return SystemIcons.Application;
    }
}
