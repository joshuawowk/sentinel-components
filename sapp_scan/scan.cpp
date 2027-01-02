/* sapp_scan: the C API over zxing-cpp's ReadBarcodes(). */
#include <cstring>
#include <new>
#include <string>
#include "sdkconfig.h"
#include "ReadBarcode.h"
#include "Version.h"
#include "sapp_scan.h"

#if !CONFIG_COMPILER_CXX_EXCEPTIONS
#error "sapp_scan needs CONFIG_COMPILER_CXX_EXCEPTIONS=y: zxing-cpp's decoders throw and catch"
#endif

using namespace ZXing;

static BarcodeFormats formats_of(uint32_t f)
{
    if (f == 0 || (f & SCAN_ALL) == SCAN_ALL) {
        return BarcodeFormats(BarcodeFormat::AllReadable);
    }
    std::vector<BarcodeFormat> v;
    if (f & SCAN_QR) {
        v.push_back(BarcodeFormat::QRCode);
    }
    if (f & SCAN_DATAMATRIX) {
        v.push_back(BarcodeFormat::DataMatrix);
    }
    if (f & SCAN_PDF417) {
        v.push_back(BarcodeFormat::PDF417);
    }
    if (f & SCAN_AZTEC) {
        v.push_back(BarcodeFormat::Aztec);
    }
    if (f & SCAN_LINEAR) {
        v.push_back(BarcodeFormat::AllLinear);
    }
    return BarcodeFormats(std::move(v));
}

static int read_view(const ImageView &img, const scan_opts_t *opts, scan_result_t *out, int max)
{
    scan_opts_t o = {};
    if (opts) {
        o = *opts;
    }
    int limit = o.max_codes > 0 && o.max_codes < max ? o.max_codes : max;
    try {
        ReaderOptions ro;
        ro.setFormats(formats_of(o.formats));
        ro.setTryHarder(o.try_harder);
        ro.setTryRotate(o.try_harder);
        ro.setTryInvert(o.try_invert);
        ro.setTryDownscale(true);
        ro.setGiveUp(o.give_up, o.give_up_arg);
        ro.setMaxNumberOfSymbols((uint8_t)(limit > 255 ? 255 : limit));
        Barcodes found = ReadBarcodes(img, ro);
        int n = 0;
        for (const Barcode &b : found) {
            if (!b.isValid() || n >= limit) {
                continue;
            }
            scan_result_t *r = &out[n++];
            memset(r, 0, sizeof(*r));
            std::string_view name = Name(b.format());
            size_t nl = name.size() < sizeof(r->format) - 1 ? name.size() : sizeof(r->format) - 1;
            memcpy(r->format, name.data(), nl);
            std::string text = b.text();
            size_t tl = text.size();
            if (tl > SCAN_TEXT_MAX - 1) {
                tl = SCAN_TEXT_MAX - 1;
                r->truncated = true;
            }
            memcpy(r->text, text.data(), tl);
            const auto &p = b.position();
            for (int i = 0; i < 4; i++) {
                r->x[i] = p[i].x;
                r->y[i] = p[i].y;
            }
        }
        return n;
    } catch (const std::bad_alloc &) {
        return -1;
    } catch (...) {
        return -1;
    }
}

extern "C" int scan_grey(const uint8_t *grey, int width, int height, int stride, const scan_opts_t *opts,
                         scan_result_t *out, int max)
{
    if (!grey || !out || max <= 0 || width <= 0 || height <= 0 || (stride && stride < width)) {
        return -1;
    }
    return read_view(ImageView(grey, width, height, ImageFormat::Lum, stride ? stride : width, 1), opts, out, max);
}

extern "C" int scan_yuyv(const uint8_t *yuyv, int width, int height, int stride, const scan_opts_t *opts,
                         scan_result_t *out, int max)
{
    if (!yuyv || !out || max <= 0 || width <= 0 || height <= 0 || (stride && stride < width * 2)) {
        return -1;
    }
    return read_view(ImageView(yuyv, width, height, ImageFormat::Lum, stride ? stride : width * 2, 2), opts, out,
                     max);
}

extern "C" const char *scan_version(void)
{
    return "zxing-cpp " ZXING_VERSION_STR;
}
