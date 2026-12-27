using System.Windows.Controls.Primitives;
using System.Windows.Media.Imaging;
namespace FlowDesk;

// Fixed-height rows keep layout work independent of directory size.
public sealed class TilePanel : VirtualizingPanel, IScrollInfo
{
    const double RowHeight = 148;
    int columns = 1, first;
    public ScrollViewer? ScrollOwner { get; set; }
    public bool CanHorizontallyScroll { get; set; }
    public bool CanVerticallyScroll { get; set; }
    public double ExtentWidth => ViewportWidth;
    public double ExtentHeight { get; private set; }
    public double ViewportWidth { get; private set; }
    public double ViewportHeight { get; private set; }
    public double HorizontalOffset => 0;
    public double VerticalOffset { get; private set; }
    public void SetHorizontalOffset(double offset) { }
    public void SetVerticalOffset(double offset)
    {
        var y = Math.Clamp(offset, 0, Math.Max(0, ExtentHeight - ViewportHeight));
        if (y == VerticalOffset) return;
        VerticalOffset = y; InvalidateMeasure(); ScrollOwner?.InvalidateScrollInfo();
    }
    public void LineUp() => SetVerticalOffset(VerticalOffset - 42);
    public void LineDown() => SetVerticalOffset(VerticalOffset + 42);
    public void MouseWheelUp() => SetVerticalOffset(VerticalOffset - RowHeight);
    public void MouseWheelDown() => SetVerticalOffset(VerticalOffset + RowHeight);
    public void PageUp() => SetVerticalOffset(VerticalOffset - ViewportHeight);
    public void PageDown() => SetVerticalOffset(VerticalOffset + ViewportHeight);
    public void LineLeft() { }
    public void LineRight() { }
    public void PageLeft() { }
    public void PageRight() { }
    public void MouseWheelLeft() { }
    public void MouseWheelRight() { }
    protected override void BringIndexIntoView(int index)
    {
        double top = index / columns * RowHeight;
        if (top < VerticalOffset) SetVerticalOffset(top);
        else if (top + RowHeight > VerticalOffset + ViewportHeight) SetVerticalOffset(top + RowHeight - ViewportHeight);
    }
    public Rect MakeVisible(Visual visual, Rect rectangle)
    {
        var item = ItemsControl.ContainerFromElement(ItemsControl.GetItemsOwner(this), visual);
        if (item != null) BringIndexIntoView(ItemsControl.GetItemsOwner(this).ItemContainerGenerator.IndexFromContainer(item));
        return rectangle;
    }
    protected override void OnItemsChanged(object sender, ItemsChangedEventArgs e)
    {
        base.OnItemsChanged(sender, e);
        if (e.Action == System.Collections.Specialized.NotifyCollectionChangedAction.Reset) VerticalOffset = 0;
        InvalidateMeasure();
    }
    protected override Size MeasureOverride(Size size)
    {
        int count = ItemsControl.GetItemsOwner(this).Items.Count;
        ViewportWidth = double.IsFinite(size.Width) ? size.Width : 320;
        ViewportHeight = double.IsFinite(size.Height) ? size.Height : 450;
        int nextColumns = Math.Max(1, (int)(ViewportWidth / 132));
        if (nextColumns != columns)
        {
            // Keep the same images in view across pane resizing and preview toggles.
            int anchor = (int)(VerticalOffset / RowHeight) * columns;
            if (ItemsControl.GetItemsOwner(this) is ListBox box && box.SelectedIndex >= anchor &&
                box.SelectedIndex < anchor + InternalChildren.Count) anchor = box.SelectedIndex;
            VerticalOffset = anchor / nextColumns * RowHeight;
            columns = nextColumns;
        }
        ExtentHeight = ((count + columns - 1) / columns) * RowHeight;
        VerticalOffset = Math.Clamp(VerticalOffset, 0, Math.Max(0, ExtentHeight - ViewportHeight));
        ScrollOwner?.InvalidateScrollInfo();
        first = (int)(VerticalOffset / RowHeight) * columns;
        int end = Math.Min(count, (int)Math.Ceiling((VerticalOffset + ViewportHeight) / RowHeight) * columns);
        var children = InternalChildren;
        var gen = ItemContainerGenerator;
        for (int j = children.Count - 1; j >= 0; j--)
        {
            var position = new GeneratorPosition(j, 0);
            int index = gen.IndexFromGeneratorPosition(position);
            if (index >= first && index < end) continue;
            gen.Remove(position, 1); RemoveInternalChildRange(j, 1);
        }
        var start = gen.GeneratorPositionFromIndex(first);
        using (gen.StartAt(start, GeneratorDirection.Forward, true))
        {
            for (int index = first; index < end; index++)
            {
                var item = (UIElement)gen.GenerateNext(out bool fresh);
                if (fresh)
                {
                    InsertInternalChild(index - first, item);
                    gen.PrepareItemContainer(item);
                }
                item.Measure(new Size(ViewportWidth / columns, RowHeight));
            }
        }
        return new Size(ViewportWidth, ViewportHeight);
    }
    protected override Size ArrangeOverride(Size size)
    {
        double width = size.Width / columns;
        for (int j = 0; j < InternalChildren.Count; j++)
            InternalChildren[j].Arrange(new Rect(j % columns * width, (first + j) / columns * RowHeight - VerticalOffset, width, RowHeight));
        return size;
    }
}

static class Pictures
{
    static readonly SemaphoreSlim workers = new(2), videoWorker = new(1);
    const long Limit = 24 * 1024 * 1024;
    internal static long CacheBytes { get; private set; }
    static long Bytes(BitmapSource image) => (long)image.PixelHeight * image.PixelWidth * Math.Max(4, (image.Format.BitsPerPixel + 7) / 8);
    static readonly Dictionary<Entry, LinkedListNode<(Entry Key, BitmapSource Image)>> cache = [];
    static readonly LinkedList<(Entry Key, BitmapSource Image)> recent = new();
    internal static int Decodes;
    static bool minimized;
    internal static void SetMinimized(bool value)
    {
        minimized = value;
        if (value) { cache.Clear(); recent.Clear(); CacheBytes = 0; }
    }
    internal static int Cached => cache.Count;
    internal static bool Supports(Entry e) => !e.Folder && Path.GetExtension(e.Name).ToLowerInvariant() is
        ".jpg" or ".jpeg" or ".png" or ".gif" or ".bmp" or ".tiff" or ".tif" or ".webp" or ".heic" or ".ico";
    internal static FileStream Read(string path) => new(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
    static (BitmapSource Image, int Width, int Height) Decode(Entry entry, int edge, CancellationToken token)
    {
        token.ThrowIfCancellationRequested();
        Interlocked.Increment(ref Decodes);
        using var file = Read(entry.Path);
        var frame = BitmapFrame.Create(file, BitmapCreateOptions.DelayCreation, BitmapCacheOption.None);
        int w = frame.PixelWidth, h = frame.PixelHeight;
        if (w < 1 || h < 1 || (long)w * h > 80_000_000) throw new IOException("图像尺寸过大");
        token.ThrowIfCancellationRequested();
        file.Position = 0;
        var bmp = new BitmapImage();
        bmp.BeginInit(); bmp.CacheOption = BitmapCacheOption.OnLoad; bmp.StreamSource = file;
        bmp.CreateOptions = BitmapCreateOptions.IgnoreColorProfile;
        if (w >= h) bmp.DecodePixelWidth = Math.Min(w, edge);
        else bmp.DecodePixelHeight = Math.Min(h, edge);
        bmp.EndInit(); bmp.Freeze();
        return (bmp, w, h);
    }
    // Cache bookkeeping stays on the UI thread. Only decoded thumbnails are retained.
    public static async Task<BitmapSource> Get(Entry entry, bool small, CancellationToken token, Action<int, int>? size = null)
    {
        if (small && cache.TryGetValue(entry, out var node))
        {
            recent.Remove(node); recent.AddFirst(node); return node.Value.Image;
        }
        bool video = MediaFrames.Video(entry);
        await Task.Delay(video ? 185 : small ? 85 : 110, token);
        var gate = video ? videoWorker : workers;
        await gate.WaitAsync(token);
        try
        {
            if (small && cache.TryGetValue(entry, out node)) return node.Value.Image;
            var (image, width, height) = video ? (await Task.Run(() => MediaFrames.Poster(entry.Path, token), token), 0, 0) : await Task.Run(() => Decode(entry, small ? 224 : 1440, token), token);
            token.ThrowIfCancellationRequested();
            size?.Invoke(width, height);
            if (small && !minimized && !cache.ContainsKey(entry))
            {
                cache.Add(entry, recent.AddFirst((entry, image)));
                CacheBytes += Bytes(image);
                while (cache.Count > 192 || CacheBytes > Limit)
                {
                    CacheBytes -= Bytes(recent.Last!.Value.Image); cache.Remove(recent.Last.Value.Key); recent.RemoveLast();
                }
            }
            return image;
        }
        finally { gate.Release(); }
    }
}

public sealed class TileImage : Image
{
    CancellationTokenSource? work;
    public TileImage()
    {
        Loaded += (_, _) => Refresh(); Unloaded += (_, _) => Clear();
        DataContextChanged += (_, _) => Refresh();
        SizeChanged += (_, _) => UpdateClip();
    }
    void UpdateClip()
    {
        if (ActualWidth > 0 && ActualHeight > 0) Clip = new RectangleGeometry(new Rect(0, 0, ActualWidth, ActualHeight), 6, 6);
        else Clip = null;
    }
    void Clear() { work?.Cancel(); work = null; Source = null; }
    async void Refresh()
    {
        Clear();
        if (!IsLoaded || DataContext is not Entry item || (!Pictures.Supports(item) && !MediaFrames.Video(item))) return;
        work = new(); var token = work.Token;
        try
        {
            var bmp = await Pictures.Get(item, true, token);
            if (!token.IsCancellationRequested) { Source = bmp; UpdateClip(); }
        }
        catch (Exception) {/* Keep the type icon for missing files or unavailable codecs. */}
    }
}
