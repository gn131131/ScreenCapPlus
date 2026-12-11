namespace ScreenCapPlus;

sealed class CaptureOverlayForm : Form
{
    readonly CaptureSession _session;
    readonly Screen _screen;
    readonly Bitmap _snapshot;

    public Screen TargetScreen => _screen;

    public CaptureOverlayForm(CaptureSession session, Screen screen, Bitmap snapshot)
    {
        _session = session;
        _screen = screen;
        _snapshot = snapshot;

        FormBorderStyle = FormBorderStyle.None;
        ShowInTaskbar = false;
        TopMost = true;
        StartPosition = FormStartPosition.Manual;
        Bounds = screen.Bounds;
        Cursor = Cursors.Cross;
        DoubleBuffered = true;
        KeyPreview = true;
        BackColor = Color.Black;
    }

    protected override void OnShown(EventArgs e)
    {
        base.OnShown(e);
        Bounds = _screen.Bounds;
        TopMost = true;
        Cursor = Cursors.Cross;
    }

    protected override void OnMouseEnter(EventArgs e)
    {
        base.OnMouseEnter(e);
        Cursor = Cursors.Cross;
        Activate();
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        base.OnKeyDown(e);
        if (e.KeyCode == Keys.Escape)
            _session.Cancel();
    }

    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        if (keyData == Keys.Escape)
        {
            _session.Cancel();
            return true;
        }
        return base.ProcessCmdKey(ref msg, keyData);
    }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        base.OnMouseDown(e);
        if (e.Button != MouseButtons.Left)
            return;

        Capture = true;
        _session.BeginSelect(PointToScreen(e.Location));
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        if (!Capture)
            return;

        _session.MoveSelect(PointToScreen(e.Location));
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        if (e.Button != MouseButtons.Left)
            return;

        Capture = false;
        _session.EndSelect(PointToScreen(e.Location));
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.DrawImageUnscaled(_snapshot, 0, 0);

        var selectionScreen = _session.SelectionScreenRect;
        Rectangle localSelection = Rectangle.Empty;
        if (selectionScreen is { } sel)
        {
            var inter = Rectangle.Intersect(sel, _screen.Bounds);
            if (inter.Width > 0 && inter.Height > 0)
            {
                localSelection = new Rectangle(
                    inter.X - _screen.Bounds.X,
                    inter.Y - _screen.Bounds.Y,
                    inter.Width,
                    inter.Height);
            }
        }

        using (var dim = new SolidBrush(Color.FromArgb(110, 0, 0, 0)))
        {
            if (localSelection.Width > 0 && localSelection.Height > 0)
            {
                g.SetClip(localSelection, System.Drawing.Drawing2D.CombineMode.Exclude);
                g.FillRectangle(dim, ClientRectangle);
                g.ResetClip();
            }
            else
            {
                g.FillRectangle(dim, ClientRectangle);
            }
        }

        if (localSelection.Width <= 0 || localSelection.Height <= 0 || selectionScreen is null)
            return;

        using var border = new Pen(Color.FromArgb(0, 174, 255), 1.5f);
        g.DrawRectangle(
            border,
            localSelection.X,
            localSelection.Y,
            localSelection.Width - 1,
            localSelection.Height - 1);

        var tipHost = Screen.FromPoint(selectionScreen.Value.Location);
        if (ReferenceEquals(tipHost, _screen) || tipHost.Bounds == _screen.Bounds)
        {
            var tip = $"{selectionScreen.Value.Width} × {selectionScreen.Value.Height}";
            var tipSize = g.MeasureString(tip, Font);
            var tipPos = new PointF(
                localSelection.X,
                Math.Max(0, localSelection.Y - tipSize.Height - 4));
            using var bg = new SolidBrush(Color.FromArgb(180, 0, 0, 0));
            g.FillRectangle(bg, tipPos.X, tipPos.Y, tipSize.Width + 6, tipSize.Height + 2);
            g.DrawString(tip, Font, Brushes.White, tipPos.X + 3, tipPos.Y + 1);
        }
    }

    protected override void Dispose(bool disposing) => base.Dispose(disposing);
}
