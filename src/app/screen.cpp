#include "screen.hpp"
#include "../log.hpp"
#include "../rmioc/device.hpp"
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstring>
#include <ostream>
#include <stdexcept>
#include <rfb/rfbclient.h>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <sstream>
#include <vector>
// IWYU pragma: no_include <type_traits>

namespace chrono = std::chrono;

namespace app
{

// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,cppcoreguidelines-avoid-non-const-global-variables,cppcoreguidelines-avoid-magic-numbers)
void* screen::instance_tag = reinterpret_cast<void*>(6803);

screen::screen(screen_provider_t& screen_provider, rfbClient* vnc_client)
: screen_provider(screen_provider)
, vnc_client(vnc_client)
, repaint_mode(repaint_modes::standard)
, standard_repaint_delay(500)
, fast_repaint_delay(50) // 15 FPS
, standard_waveform_mode(REFRESH_MODE_UI)
, fast_waveform_mode(REFRESH_MODE_ANIMATE)
{
    char *env_waveform = std::getenv("VNSEE_WAVEFORM_MODE");

    if (env_waveform != NULL) {
        if (strcmp(env_waveform, "FASTEST") == 0) {
            standard_repaint_delay = chrono::milliseconds(50);
            standard_waveform_mode = REFRESH_MODE_ANIMATE;
        } else if (strcmp(env_waveform, "FAST") == 0) {
            standard_repaint_delay = chrono::milliseconds(200);
            standard_waveform_mode = REFRESH_MODE_FAST;
        } else if (strcmp(env_waveform, "STANDARD") == 0) {
            standard_repaint_delay = chrono::milliseconds(500);
            standard_waveform_mode = REFRESH_MODE_UI;
        } else if (strcmp(env_waveform, "SLOW") == 0) {
            standard_repaint_delay = chrono::milliseconds(1000);
            standard_waveform_mode = REFRESH_MODE_CONTENT;
        }
    }

    rfbClientSetClientData(
        this->vnc_client,
        screen::instance_tag,
        this
    );

    // Pixel format asked from the server: RGB565 (default) or 32-bit
    // (VNSEE_BPP=32, for servers that ignore a 16-bit request).
    const char* env_bpp = std::getenv("VNSEE_BPP");
    if (env_bpp != nullptr && std::strcmp(env_bpp, "32") == 0)
    {
        this->srv_bpp = 32;
        this->vnc_client->format.bitsPerPixel = 32;
        this->vnc_client->format.depth = 24;
        this->vnc_client->format.redShift = 16;
        this->vnc_client->format.redMax = 255;
        this->vnc_client->format.greenShift = 8;
        this->vnc_client->format.greenMax = 255;
        this->vnc_client->format.blueShift = 0;
        this->vnc_client->format.blueMax = 255;
    }
    else
    {
        this->vnc_client->format.bitsPerPixel = 16;
        this->vnc_client->format.depth = 16;
        this->vnc_client->format.redShift = 11;
        this->vnc_client->format.redMax = (1U << 5) - 1;
        this->vnc_client->format.greenShift = 5;
        this->vnc_client->format.greenMax = (1U << 6) - 1;
        this->vnc_client->format.blueShift = 0;
        this->vnc_client->format.blueMax = (1U << 5) - 1;
    }

    // Rotation: VNSEE_ROTATE = auto (default: turn a landscape server a
    // quarter turn), 0, 90 or 270 (clockwise).
    const char* env_rot = std::getenv("VNSEE_ROTATE");
    if (env_rot != nullptr)
    {
        if (std::strcmp(env_rot, "0") == 0) this->rotate_pref = 0;
        else if (std::strcmp(env_rot, "90") == 0) this->rotate_pref = 90;
        else if (std::strcmp(env_rot, "270") == 0) this->rotate_pref = 270;
    }

    // QTFB supports arbitrary framebuffer sizes
    this->vnc_client->canHandleNewFBSize = true;

    char *env_encoding = std::getenv("VNSEE_ENCODING");
    if (env_encoding != NULL) {
        if (strcmp(env_encoding, "RAW") == 0) {
            this->vnc_client->appData.encodingsString = "raw";
        } else if (strcmp(env_encoding, "COPYRECT") == 0) {
            this->vnc_client->appData.encodingsString = "copyrect";
        } else if (strcmp(env_encoding, "TIGHT") == 0) {
            this->vnc_client->appData.encodingsString = "tight";
            this->vnc_client->appData.compressLevel = 9;
            this->vnc_client->appData.enableJPEG = true;
            this->vnc_client->appData.qualityLevel = 0;
        } else if (strcmp(env_encoding, "HEXTILE") == 0) {
            this->vnc_client->appData.encodingsString = "hextile";
        } else if (strcmp(env_encoding, "ZLIB") == 0) {
            this->vnc_client->appData.encodingsString = "zlib";
            this->vnc_client->appData.compressLevel = 9;
        } else if (strcmp(env_encoding, "ZLIBHEX") == 0) {
            this->vnc_client->appData.encodingsString = "zlibhex";
            this->vnc_client->appData.compressLevel = 9;
        } else if (strcmp(env_encoding, "TRLE") == 0) {
            this->vnc_client->appData.encodingsString = "trle";
        } else if (strcmp(env_encoding, "ZRLE") == 0) {
            this->vnc_client->appData.encodingsString = "zrle";
        } else if (strcmp(env_encoding, "ZYWRLE") == 0) {
            this->vnc_client->appData.encodingsString = "zywrle";
            this->vnc_client->appData.qualityLevel = 0;
        } else if (strcmp(env_encoding, "ULTRA") == 0) {
            this->vnc_client->appData.encodingsString = "ultra";
        } else if (strcmp(env_encoding, "ULTRAZIP") == 0) {
            this->vnc_client->appData.encodingsString = "ultrazip";
        } else if (strcmp(env_encoding, "CORRE") == 0) {
            this->vnc_client->appData.encodingsString = "corre";
        } else if (strcmp(env_encoding, "RRE") == 0) {
            this->vnc_client->appData.encodingsString = "rre";
        }
    } else {
        this->vnc_client->appData.encodingsString = "copyrect";
    }

    this->vnc_client->appData.useRemoteCursor = true;
    this->vnc_client->MallocFrameBuffer = screen::create_framebuf;
    this->vnc_client->GotFrameBufferUpdate = screen::commit_updates;
}

void screen::repaint()
{
    rmioc::screen* screen = screen_provider.fetch();
    if(!screen)
        return;
    
    // Clear the has_update flag only in standard repaint mode
    // In fast mode, a clean update will be needed in the future
    if (this->repaint_mode == repaint_modes::standard)
    {
        this->update_info.has_update = false;
    }

    this->last_repaint = chrono::steady_clock::now();

    vnsee::log::print("Screen update")
        << this->update_info.w << 'x' << this->update_info.h << '+'
        << this->update_info.x << '+' << this->update_info.y << '\n';

    screen->update(
        this->update_info.x, this->update_info.y,
        this->update_info.w, this->update_info.h,
        this->repaint_mode == repaint_modes::standard
            ? standard_waveform_mode
            : fast_waveform_mode
    );
}

auto screen::get_xres() -> int
{
    if(rmioc::screen* screen = screen_provider.fetch())
        return screen->get_xres();
    else
        return -1;
}

auto screen::get_yres() -> int
{
    if(rmioc::screen* screen = screen_provider.fetch())
        return screen->get_yres();
    else
        return -1;
}

void screen::set_repaint_mode(repaint_modes mode)
{
    this->repaint_mode = mode;

    vnsee::log::print("Screen update") << (mode == repaint_modes::standard
        ? "Switched to standard mode\n"
        : "Switched to fast mode\n");
}

auto screen::event_loop() -> event_loop_status
{
    if (this->update_info.has_update)
    {
        auto next_update_time = this->last_repaint + (
            this->repaint_mode == repaint_modes::standard
            ? standard_repaint_delay
            : fast_repaint_delay
        );

        auto now = chrono::steady_clock::now();
        long wait_time = chrono::duration_cast<chrono::milliseconds>(
            next_update_time - now
        ).count();

        if (wait_time <= 0)
        {
            this->repaint();
        }
        else
        {
            // Wait until the next update is due
            return {
                /* quit = */ false,
                /* timeout = */ wait_time
            };
        }
    }

    return {/* quit = */ false, /* timeout = */ -1};
}

auto screen::create_framebuf(rfbClient* vnc_client) -> rfbBool
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    auto* that = reinterpret_cast<screen*>(
        rfbClientGetClientData(
            vnc_client,
            screen::instance_tag
        ));

    if (vnc_client->width <= 0 || vnc_client->height <= 0)
    {
        std::stringstream msg;
        msg << "Invalid server resolution ("
            << vnc_client->width << 'x' << vnc_client->height << ")";
        throw std::runtime_error{msg.str()};
    }

    // The tablet's surface is always native (1620x2160 on the Paper Pro);
    // the server's picture is rotated and scaled into it here.
    if (that->screen_provider.fetch() == nullptr)
    {
        that->screen_provider.create(std::nullopt);
    }

    auto* screen = that->screen_provider.fetch();

    if (screen == nullptr)
    {
        throw std::runtime_error{"Unable to open the tablet's screen"};
    }

    that->srv_w = vnc_client->width;
    that->srv_h = vnc_client->height;
    that->server_fb.assign(
        static_cast<std::size_t>(that->srv_w) * that->srv_h * (that->srv_bpp / 8), 0xFF);
    vnc_client->frameBuffer = that->server_fb.data();

    that->setup_mapping();

    std::cerr << "Server " << that->srv_w << 'x' << that->srv_h
        << ", rotated " << that->rot << ", shown at " << that->dw << 'x'
        << that->dh << '+' << that->ox << '+' << that->oy << " on "
        << screen->get_xres() << 'x' << screen->get_yres() << '\n';

    // Blank the whole surface; the picture follows with the first update.
    auto* fb = reinterpret_cast<std::uint16_t*>(screen->get_data());
    std::fill(fb, fb + static_cast<std::size_t>(screen->get_xres()) * screen->get_yres(), 0xFFFF);
    that->add_dirty(0, 0, screen->get_xres(), screen->get_yres());

    return TRUE;
}

void screen::setup_mapping()
{
    rmioc::screen* scr = screen_provider.fetch();
    const int xres = scr->get_xres();
    const int yres = scr->get_yres();

    if (this->rotate_pref == -1)
    {
        this->rot = (this->srv_w > this->srv_h) == (xres > yres) ? 0 : 90;
    }
    else
    {
        this->rot = this->rotate_pref;
    }

    this->rw = this->rot == 0 ? this->srv_w : this->srv_h;
    this->rh = this->rot == 0 ? this->srv_h : this->srv_w;

    // Fit: the largest size that keeps the aspect ratio.
    if (static_cast<long long>(xres) * this->rh <= static_cast<long long>(yres) * this->rw)
    {
        this->dw = xres;
        this->dh = static_cast<int>(static_cast<long long>(this->rh) * xres / this->rw);
    }
    else
    {
        this->dh = yres;
        this->dw = static_cast<int>(static_cast<long long>(this->rw) * yres / this->rh);
    }
    this->dw = std::max(1, std::min(this->dw, xres));
    this->dh = std::max(1, std::min(this->dh, yres));
    this->ox = (xres - this->dw) / 2;
    this->oy = (yres - this->dh) / 2;

    auto spans = [](int n_dst, int n_src, std::vector<int>& a, std::vector<int>& b)
    {
        a.resize(n_dst);
        b.resize(n_dst);
        for (int i = 0; i < n_dst; ++i)
        {
            int lo = static_cast<int>(static_cast<long long>(i) * n_src / n_dst);
            int hi = static_cast<int>(static_cast<long long>(i + 1) * n_src / n_dst);
            lo = std::min(lo, n_src - 1);
            hi = std::max(lo + 1, std::min(hi, n_src));
            a[i] = lo;
            b[i] = hi;
        }
    };
    spans(this->dw, this->rw, this->ua, this->ub);
    spans(this->dh, this->rh, this->va, this->vb);
}

void screen::map_touch(int& x, int& y) const
{
    if (this->dw <= 0 || this->dh <= 0)
    {
        return;
    }

    int i = std::max(0, std::min(x - this->ox, this->dw - 1));
    int j = std::max(0, std::min(y - this->oy, this->dh - 1));
    int u = (this->ua[i] + this->ub[i] - 1) / 2;
    int v = (this->va[j] + this->vb[j] - 1) / 2;

    switch (this->rot)
    {
    case 90: x = v; y = this->srv_h - 1 - u; break;
    case 270: x = this->srv_w - 1 - v; y = u; break;
    default: x = u; y = v; break;
    }
}

namespace
{
inline void unpack(const std::uint8_t* base, int bpp, std::size_t idx,
                   unsigned& r, unsigned& g, unsigned& b)
{
    if (bpp == 16)
    {
        std::uint16_t p = reinterpret_cast<const std::uint16_t*>(base)[idx];
        unsigned r5 = (p >> 11) & 0x1F, g6 = (p >> 5) & 0x3F, b5 = p & 0x1F;
        r += (r5 << 3) | (r5 >> 2);
        g += (g6 << 2) | (g6 >> 4);
        b += (b5 << 3) | (b5 >> 2);
    }
    else
    {
        std::uint32_t p = reinterpret_cast<const std::uint32_t*>(base)[idx];
        r += (p >> 16) & 0xFF;
        g += (p >> 8) & 0xFF;
        b += p & 0xFF;
    }
}
} // namespace

void screen::blit(int x, int y, int w, int h)
{
    rmioc::screen* scr = screen_provider.fetch();
    if (scr == nullptr || this->dw <= 0)
    {
        return;
    }

    // The changed rectangle in rotated source coordinates.
    int u_lo, u_hi, v_lo, v_hi;
    switch (this->rot)
    {
    case 90:
        u_lo = this->srv_h - y - h; u_hi = this->srv_h - y; v_lo = x; v_hi = x + w; break;
    case 270:
        u_lo = y; u_hi = y + h; v_lo = this->srv_w - x - w; v_hi = this->srv_w - x; break;
    default:
        u_lo = x; u_hi = x + w; v_lo = y; v_hi = y + h; break;
    }

    // Screen columns and rows whose source spans touch it.
    auto first = [](const std::vector<int>& hi, int lo_val) {
        return static_cast<int>(std::upper_bound(hi.begin(), hi.end(), lo_val) - hi.begin());
    };
    auto last = [](const std::vector<int>& lo, int hi_val) {
        return static_cast<int>(std::lower_bound(lo.begin(), lo.end(), hi_val) - lo.begin());
    };
    int i0 = first(this->ub, u_lo), i1 = last(this->ua, u_hi);
    int j0 = first(this->vb, v_lo), j1 = last(this->va, v_hi);
    if (i0 >= i1 || j0 >= j1)
    {
        return;
    }

    const int xres = scr->get_xres();
    auto* fb = reinterpret_cast<std::uint16_t*>(scr->get_data());
    const std::uint8_t* src = this->server_fb.data();
    const int bpp = this->srv_bpp;
    const std::size_t sw = this->srv_w;

    for (int j = j0; j < j1; ++j)
    {
        std::uint16_t* row = fb + static_cast<std::size_t>(this->oy + j) * xres + this->ox;
        for (int i = i0; i < i1; ++i)
        {
            unsigned r = 0, g = 0, b = 0, n = 0;
            for (int v = this->va[j]; v < this->vb[j]; ++v)
            {
                for (int u = this->ua[i]; u < this->ub[i]; ++u)
                {
                    std::size_t sx, sy;
                    switch (this->rot)
                    {
                    case 90: sx = v; sy = this->srv_h - 1 - u; break;
                    case 270: sx = this->srv_w - 1 - v; sy = u; break;
                    default: sx = u; sy = v; break;
                    }
                    unpack(src, bpp, sy * sw + sx, r, g, b);
                    ++n;
                }
            }
            r /= n; g /= n; b /= n;
            row[i] = static_cast<std::uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
        }
    }

    this->add_dirty(this->ox + i0, this->oy + j0, i1 - i0, j1 - j0);
}

void screen::add_dirty(int x, int y, int w, int h)
{
    if (this->update_info.has_update)
    {
        int left_x = std::min(x, this->update_info.x);
        int top_y = std::min(y, this->update_info.y);
        int right_x = std::max(x + w, this->update_info.x + this->update_info.w);
        int bottom_y = std::max(y + h, this->update_info.y + this->update_info.h);

        this->update_info.x = left_x;
        this->update_info.y = top_y;
        this->update_info.w = right_x - left_x;
        this->update_info.h = bottom_y - top_y;
    }
    else
    {
        this->update_info.x = x;
        this->update_info.y = y;
        this->update_info.w = w;
        this->update_info.h = h;
        this->update_info.has_update = true;
    }
}

void screen::commit_updates(rfbClient* vnc_client, int x, int y, int w, int h)
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    auto* that = reinterpret_cast<screen*>(
        rfbClientGetClientData(
            vnc_client,
            screen::instance_tag
        ));

    vnsee::log::print("VNC update") << w << 'x' << h << '+' << x << '+' << y << '\n';

    // Convert the changed rectangle onto the tablet's surface now; the
    // e-ink refresh of the merged region follows in event_loop().
    that->blit(x, y, w, h);
}

} // namespace app
