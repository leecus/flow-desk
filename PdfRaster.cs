using System.Runtime.InteropServices;
using System.Windows.Media.Imaging;

namespace FlowDesk;

// PDFium calls are serialized. Read only requested byte ranges, never map a whole document into managed memory.
static class PdfRaster
{
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    delegate int GetBlock(IntPtr context, uint offset, IntPtr output, uint length);
    [StructLayout(LayoutKind.Sequential)]
    struct FileAccess { public uint Length; public IntPtr Read, Context; }
    [DllImport("pdfium")] static extern void FPDF_InitLibrary();
    [DllImport("pdfium")] static extern void FPDF_DestroyLibrary();
    [DllImport("pdfium")] static extern IntPtr FPDF_LoadCustomDocument(IntPtr access, IntPtr password);
    [DllImport("pdfium")] static extern void FPDF_CloseDocument(IntPtr document);
    [DllImport("pdfium")] static extern int FPDF_GetPageCount(IntPtr document);
    [DllImport("pdfium")] static extern IntPtr FPDF_LoadPage(IntPtr document, int index);
    [DllImport("pdfium")] static extern void FPDF_ClosePage(IntPtr page);
    [DllImport("pdfium")] static extern float FPDF_GetPageWidthF(IntPtr page);
    [DllImport("pdfium")] static extern float FPDF_GetPageHeightF(IntPtr page);
    [DllImport("pdfium")] static extern IntPtr FPDFBitmap_Create(int width, int height, int alpha);
    [DllImport("pdfium")] static extern int FPDFBitmap_FillRect(IntPtr image, int left, int top, int width, int height, uint color);
    [DllImport("pdfium")] static extern void FPDF_RenderPageBitmap(IntPtr bitmap, IntPtr page, int x, int y, int width, int height, int rotation, int flags);
    [DllImport("pdfium")] static extern IntPtr FPDFBitmap_GetBuffer(IntPtr bitmap);
    [DllImport("pdfium")] static extern int FPDFBitmap_GetStride(IntPtr bitmap);
    [DllImport("pdfium")] static extern void FPDFBitmap_Destroy(IntPtr bitmap);
    static readonly object gate = new();
    internal static (BitmapSource Image, uint Pages) Page(string path, uint index, CancellationToken token)
    {
        lock (gate)
        {
            token.ThrowIfCancellationRequested();
            using var file = Pictures.Read(path);
            var buffer = new byte[64 * 1024];
            GetBlock read = (_, offset, output, length) =>
            {
                try
                {
                    file.Position = offset;
                    while (length > 0)
                    {
                        if (token.IsCancellationRequested) return 0;
                        int n = (int)Math.Min(buffer.Length, length);
                        file.ReadExactly(buffer, 0, n); Marshal.Copy(buffer, 0, output, n);
                        output += n; length -= (uint)n;
                    }
                    return 1;
                }
                catch { return 0; }
            };
            var access = new FileAccess { Length = checked((uint)file.Length), Read = Marshal.GetFunctionPointerForDelegate(read) };
            FPDF_InitLibrary();
            IntPtr ptr = IntPtr.Zero, doc = IntPtr.Zero, page = IntPtr.Zero, image = IntPtr.Zero;
            try
            {
                ptr = Marshal.AllocHGlobal(Marshal.SizeOf<FileAccess>());
                Marshal.StructureToPtr(access, ptr, false);
                doc = FPDF_LoadCustomDocument(ptr, IntPtr.Zero);
                if (doc == IntPtr.Zero) throw new InvalidDataException();
                int count = FPDF_GetPageCount(doc);
                if (index >= count) throw new InvalidDataException();
                page = FPDF_LoadPage(doc, (int)index);
                if (page == IntPtr.Zero) throw new InvalidDataException();
                double w = FPDF_GetPageWidthF(page), h = FPDF_GetPageHeightF(page);
                if (!double.IsFinite(w + h) || w <= 0 || h <= 0) throw new InvalidDataException();
                double scale = 1280 / Math.Max(w, h);
                int width = Math.Max(1, (int)(w * scale)), height = Math.Max(1, (int)(h * scale));
                token.ThrowIfCancellationRequested();
                image = FPDFBitmap_Create(width, height, 0);
                if (image == IntPtr.Zero) throw new IOException();
                FPDFBitmap_FillRect(image, 0, 0, width, height, 0xffffffff);
                FPDF_RenderPageBitmap(image, page, 0, 0, width, height, 0, 1);
                token.ThrowIfCancellationRequested();
                int stride = FPDFBitmap_GetStride(image);
                var result = BitmapSource.Create(width, height, 96, 96, PixelFormats.Bgr32, null, FPDFBitmap_GetBuffer(image), stride * height, stride);
                result.Freeze();
                return (result, (uint)count);
            }
            finally
            {
                if (image != IntPtr.Zero) FPDFBitmap_Destroy(image);
                if (page != IntPtr.Zero) FPDF_ClosePage(page);
                if (doc != IntPtr.Zero) FPDF_CloseDocument(doc);
                Marshal.FreeHGlobal(ptr); GC.KeepAlive(read); FPDF_DestroyLibrary();
            }
        }
    }
}
