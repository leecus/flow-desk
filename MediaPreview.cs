
using Windows.Media.Editing;
using Windows.Media.MediaProperties;
using Windows.Storage;
using Windows.Storage.FileProperties;
using Windows.Storage.Streams;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace FlowDesk;

static class MediaFrames
{
    public static bool Video(Entry e) => !e.Folder && Path.GetExtension(e.Name).ToLowerInvariant() is
        ".mp4" or ".m4v" or ".avi" or ".mov" or ".wmv" or ".mkv" or ".webm" or ".mpg" or ".mpeg" or ".3gp" or ".m2ts";
    static BitmapSource Load(IRandomAccessStream stream, int width)
    {
        stream.Seek(0);
        using var source = stream.AsStreamForRead();
        var bmp = new BitmapImage();
        bmp.BeginInit(); bmp.StreamSource = source; bmp.CacheOption = BitmapCacheOption.OnLoad;
        bmp.DecodePixelWidth = width; bmp.EndInit(); bmp.Freeze(); return bmp;
    }
    internal static int VideoRequests;
    public static async Task<BitmapSource> Poster(string path, CancellationToken token)
    {
        Interlocked.Increment(ref VideoRequests);
        var file = await StorageFile.GetFileFromPathAsync(path).AsTask(token);
        try
        {
            using var thumb = await file.GetThumbnailAsync(ThumbnailMode.VideosView, 224, ThumbnailOptions.ResizeThumbnail).AsTask(token);
            if (thumb?.Type == ThumbnailType.Image && thumb.Size > 0)
                return Load(thumb, (int)Math.Min(224, thumb.OriginalWidth));
        }
        catch (Exception) when (!token.IsCancellationRequested) { }
        token.ThrowIfCancellationRequested();
        var clip = await MediaClip.CreateFromFileAsync(file).AsTask(token);
        var format = clip.GetVideoEncodingProperties();
        var scale = 224d / Math.Max(1, Math.Max(format.Width, format.Height));
        var composition = new MediaComposition();
        composition.Clips.Add(clip);
        try
        {
            using var frame = await composition.GetThumbnailAsync(TimeSpan.FromSeconds(Math.Min(1, clip.OriginalDuration.TotalSeconds * .15)),
                Math.Max(1, (int)(format.Width * scale)), Math.Max(1, (int)(format.Height * scale)), VideoFramePrecision.NearestKeyFrame).AsTask(token);
            return Load(frame, 0);
        }
        finally { composition.Clips.Clear(); }
    }


}

sealed class PdfView : DockPanel
{
    readonly Image page = new() { Stretch = Stretch.Uniform };
    readonly ScrollViewer scroll = new();
    readonly TextBlock number = Label("读取中…", "Sub", 12);
    readonly Button prev, next;
    readonly string path;
    readonly CancellationToken token;
    uint index;
    internal uint PageNumber => index + 1;
    internal bool Ready => page.Source != null;
    public PdfView(string path, CancellationToken token)
    {
        this.path = path; this.token = token;
        var bar = Row(); bar.HorizontalAlignment = HorizontalAlignment.Center; bar.Margin = new Thickness(0, 8, 0, 0);
        this.Add(bar, Dock.Bottom);
        prev = Btn("\uE76B", "", () => Render(index - 1), "上一页", "Sub"); prev.MinHeight = 24; prev.Padding = new Thickness(7, 2, 7, 2);
        next = Btn("\uE76C", "", () => Render(index + 1), "下一页", "Sub"); next.MinHeight = 24; next.Padding = new Thickness(7, 2, 7, 2);
        number.Margin = new Thickness(6, 0, 6, 0);
        bar.Children.Add(prev); bar.Children.Add(number); bar.Children.Add(next);
        scroll.Content = page; this.Add(scroll);
        void Zoom(bool enlarge)
        {
            scroll.VerticalScrollBarVisibility = scroll.HorizontalScrollBarVisibility = enlarge ? ScrollBarVisibility.Auto : ScrollBarVisibility.Disabled;
            page.Width = enlarge ? Math.Max(640, scroll.ActualWidth * 2) : double.NaN;
        }
        Zoom(false);
        var zoomBtn = Btn("\uE71E", "", () => Zoom(double.IsNaN(page.Width)), "切换放大 / 适应窗口", "Sub"); zoomBtn.MinHeight = 24; zoomBtn.Padding = new Thickness(7, 2, 7, 2);
        bar.Children.Add(zoomBtn);
        Render(0);
    }
    internal async void Render(uint target)
    {
        prev.IsEnabled = next.IsEnabled = false;
        number.Text = "读取中…";
        try
        {
            var result = await Task.Run(() => PdfRaster.Page(path, target, token), token);
            if (token.IsCancellationRequested) return;
            index = target; page.Source = result.Image; scroll.ScrollToHome();
            number.Text = $"{index + 1} / {result.Pages}";
            prev.IsEnabled = index > 0; next.IsEnabled = index + 1 < result.Pages;
        }
        catch (OperationCanceledException) { }
        catch (Exception)
        {
            number.Text = "无法读取此页";
            if (page.Source == null) scroll.Content = Label("请检查 PDF 是否加密或损坏", "Sub", 12);
            else { prev.IsEnabled = index > 0; next.IsEnabled = target < index; }
        }
    }
}

sealed class MovieView : DockPanel, IDisposable
{
    readonly Grid screen = new();
    // One reusable decoding surface for the application's single inspector.
    static MediaElement? surface;
    readonly Button play, sound;
    readonly TextBlock clock = Label("", "Sub", 12);
    readonly Slider seek = new() { Minimum = 0, Maximum = 1, IsEnabled = false, IsMoveToPointEnabled = true };
    readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromMilliseconds(400) };
    readonly Entry item;
    readonly CancellationToken token;
    internal MediaElement? Player { get; private set; }
    bool playing, sync, disposed;
    public MovieView(Entry item, CancellationToken token)
    {
        this.item = item; this.token = token;
        var controls = new DockPanel { Margin = new Thickness(0, 6, 0, 0) };
        this.Add(controls, Dock.Bottom);
        play = controls.Add(Btn("\uE768", "", Toggle, "播放 / 暂停", "Ink"), Dock.Left); play.MinHeight = 24; play.Padding = new Thickness(7, 2, 7, 2);
        sound = controls.Add(Btn("\uE74F", "", () =>
        {
            if (Player != null) { Player.IsMuted = !Player.IsMuted; UpdateButtons(); }
        }, "静音 / 开启声音", "Sub"), Dock.Right);
        sound.MinHeight = 24; sound.Padding = new Thickness(7, 2, 7, 2);
        sound.IsEnabled = false; controls.Add(clock); clock.TextAlignment = TextAlignment.Center;
        seek.Margin = new Thickness(0, 6, 0, 0);
        this.Add(seek, Dock.Bottom);
        this.Add(screen);
        seek.ValueChanged += (_, _) => { if (!sync && Player != null && seek.IsEnabled) Player.Position = TimeSpan.FromSeconds(seek.Value); };
        timer.Tick += (_, _) => Position();
        ShowPoster();
    }
    async void ShowPoster()
    {
        try
        {
            var cover = await Pictures.Get(item, true, token);
            if (!disposed && Player == null) screen.Children.Add(new Image { Source = cover, Stretch = Stretch.Uniform });
        }
        catch (Exception) { if (!disposed && Player == null) screen.Children.Add(Label("点击播放查看视频", "Sub", 12)); }
    }
    void UpdateButtons()
    {
        play.Content = Icon(playing ? "\uE769" : "\uE768", "Accent");
        sound.Content = Icon(Player?.IsMuted == false ? "\uE767" : "\uE74F");
    }
    void Position()
    {
        if (Player == null || !Player.NaturalDuration.HasTimeSpan) return;
        var length = Player.NaturalDuration.TimeSpan;
        if (length.TotalSeconds <= 0) return;
        sync = true; seek.Maximum = length.TotalSeconds; seek.Value = Player.Position.TotalSeconds; sync = false;
        seek.IsEnabled = true;
        string Time(TimeSpan t) => $"{(int)t.TotalMinutes:00}:{t.Seconds:00}";
        clock.Text = Time(Player.Position) + " / " + Time(length);
    }
    internal void Toggle()
    {
        if (disposed) return;
        if (Player == null)
        {
            var media = surface ??= new MediaElement { LoadedBehavior = MediaState.Manual, UnloadedBehavior = MediaState.Close, Stretch = Stretch.Uniform };
            media.IsMuted = true;
            Player = media; screen.Children.Clear(); screen.Children.Add(media);
            media.MediaOpened += Opened;
            media.MediaEnded += Ended;
            media.MediaFailed += PlaybackError;
            media.MouseLeftButtonDown += Clicked;
            try { media.Source = new Uri(item.Path); } catch { Failed(); return; }
        }
        if (Player == null) return;
        if (playing) { Player.Pause(); timer.Stop(); }
        else { Player.Play(); timer.Start(); }
        playing = !playing; UpdateButtons();
    }
    void Opened(object sender, RoutedEventArgs e) { Position(); sound.IsEnabled = true; }
    void Ended(object sender, RoutedEventArgs e) { Player?.Stop(); playing = false; timer.Stop(); Position(); UpdateButtons(); }
    void PlaybackError(object? sender, ExceptionRoutedEventArgs e) { Failed(); }
    void Clicked(object sender, MouseButtonEventArgs e) => Toggle();
    void Failed()
    {
        Dispose(); play.IsEnabled = sound.IsEnabled = seek.IsEnabled = false;
        var hint = Label("此视频无法播放，请检查文件或系统解码器。", "Sub");
        hint.TextWrapping = TextWrapping.Wrap; screen.Children.Add(hint);
    }
    public void Dispose()
    {
        disposed = true; timer.Stop();
        var media = Player; Player = null;
        if (media != null)
        {
            media.MediaOpened -= Opened; media.MediaEnded -= Ended;
            media.MediaFailed -= PlaybackError; media.MouseLeftButtonDown -= Clicked;
            media.Close(); media.Source = null;
        }
        screen.Children.Clear();
    }
}
