namespace ScreenCapPlus;

/// <summary>
/// One overlay window per physical monitor. All overlays are modeless —
/// Form.ShowDialog() would disable the other overlays and block secondary-monitor input.
/// </summary>
sealed class CaptureSession : IDisposable
{
    readonly List<CaptureOverlayForm> _overlays = [];
    readonly List<(Screen Screen, Bitmap Snapshot)> _screens = [];

    Point? _startScreen;
    Point _currentScreen;
    bool _selecting;
    bool _finished;

    public Bitmap? ResultImage { get; private set; }
    public Rectangle ResultBounds { get; private set; }
    bool _resultDetached;

    public void DetachResult()
    {
        _resultDetached = true;
        ResultImage = null;
    }

    public Rectangle? SelectionScreenRect
    {
        get
        {
            if (_startScreen is null)
                return null;
            return Normalize(_startScreen.Value, _currentScreen);
        }
    }

    public DialogResult Run()
    {
        foreach (var screen in Screen.AllScreens)
        {
            var snapshot = CaptureScreen(screen);
            _screens.Add((screen, snapshot));
            var overlay = new CaptureOverlayForm(this, screen, snapshot);
            _overlays.Add(overlay);
        }

        foreach (var overlay in _overlays)
        {
            overlay.Show();
            overlay.Bounds = overlay.TargetScreen.Bounds;
            overlay.TopMost = true;
            overlay.Enabled = true;
            overlay.Cursor = Cursors.Cross;
            overlay.BringToFront();
        }

        var hot = Screen.FromPoint(Cursor.Position);
        var focus = _overlays.FirstOrDefault(o => o.TargetScreen.Equals(hot)) ?? _overlays[0];
        focus.Activate();
        focus.Focus();

        while (!_finished)
        {
            Application.DoEvents();
            Thread.Sleep(10);
        }

        return ResultImage is null ? DialogResult.Cancel : DialogResult.OK;
    }

    public void BeginSelect(Point screenPoint)
    {
        if (_finished)
            return;

        _startScreen = screenPoint;
        _currentScreen = screenPoint;
        _selecting = true;
        InvalidateAll();
    }

    public void MoveSelect(Point screenPoint)
    {
        if (!_selecting || _finished)
            return;

        _currentScreen = screenPoint;
        InvalidateAll();
    }

    public void EndSelect(Point screenPoint)
    {
        if (!_selecting || _finished || _startScreen is null)
            return;

        _selecting = false;
        _currentScreen = screenPoint;
        var rect = Normalize(_startScreen.Value, screenPoint);

        if (rect.Width < 2 || rect.Height < 2)
        {
            Cancel();
            return;
        }

        ResultImage = CropFromScreens(rect);
        ResultBounds = rect;
        Finish();
    }

    public void Cancel()
    {
        if (_finished)
            return;

        ResultImage?.Dispose();
        ResultImage = null;
        Finish();
    }

    void Finish()
    {
        if (_finished)
            return;

        _finished = true;
        _selecting = false;

        foreach (var overlay in _overlays.ToArray())
        {
            if (!overlay.IsDisposed)
                overlay.Close();
        }
    }

    void InvalidateAll()
    {
        foreach (var overlay in _overlays)
        {
            if (!overlay.IsDisposed)
                overlay.Invalidate();
        }
    }

    Bitmap CropFromScreens(Rectangle screenRect)
    {
        var result = new Bitmap(screenRect.Width, screenRect.Height);
        using var g = Graphics.FromImage(result);
        g.Clear(Color.Black);

        foreach (var (screen, snapshot) in _screens)
        {
            var inter = Rectangle.Intersect(screen.Bounds, screenRect);
            if (inter.Width <= 0 || inter.Height <= 0)
                continue;

            var src = new Rectangle(
                inter.X - screen.Bounds.X,
                inter.Y - screen.Bounds.Y,
                inter.Width,
                inter.Height);
            var dst = new Rectangle(
                inter.X - screenRect.X,
                inter.Y - screenRect.Y,
                inter.Width,
                inter.Height);
            g.DrawImage(snapshot, dst, src, GraphicsUnit.Pixel);
        }

        return result;
    }

    static Bitmap CaptureScreen(Screen screen)
    {
        var bounds = screen.Bounds;
        var bmp = new Bitmap(bounds.Width, bounds.Height);
        using var g = Graphics.FromImage(bmp);
        g.CopyFromScreen(bounds.X, bounds.Y, 0, 0, bounds.Size, CopyPixelOperation.SourceCopy);
        return bmp;
    }

    static Rectangle Normalize(Point a, Point b)
    {
        var x = Math.Min(a.X, b.X);
        var y = Math.Min(a.Y, b.Y);
        var w = Math.Abs(a.X - b.X);
        var h = Math.Abs(a.Y - b.Y);
        return new Rectangle(x, y, w, h);
    }

    public void Dispose()
    {
        foreach (var overlay in _overlays)
        {
            if (!overlay.IsDisposed)
                overlay.Dispose();
        }
        _overlays.Clear();

        foreach (var (_, snapshot) in _screens)
            snapshot.Dispose();
        _screens.Clear();

        if (!_resultDetached)
            ResultImage?.Dispose();
        ResultImage = null;
    }
}
