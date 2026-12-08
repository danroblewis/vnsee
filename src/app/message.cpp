#include "message.hpp"
#include "font8x8_basic.h"
#include "../rmioc/screen.hpp"
#include "qtfb-client.h"
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>

namespace app
{

std::atomic<bool> message_shown{false};

namespace
{
std::mutex log_mutex;
std::deque<std::string> log_lines;
constexpr std::size_t max_log_lines = 6;

void draw_text(
    std::uint16_t* fb, int fb_w, int fb_h,
    int x, int y, int scale, const std::string& text)
{
    for (unsigned char ch : text)
    {
        if (ch >= 128) ch = '?';
        const unsigned char* glyph = font8x8_basic[ch];
        for (int gy = 0; gy < 8; ++gy)
        {
            for (int gx = 0; gx < 8; ++gx)
            {
                if ((glyph[gy] >> gx) & 1U)
                {
                    for (int sy = 0; sy < scale; ++sy)
                    {
                        int py = y + gy * scale + sy;
                        if (py < 0 || py >= fb_h) continue;
                        for (int sx = 0; sx < scale; ++sx)
                        {
                            int px = x + gx * scale + sx;
                            if (px >= 0 && px < fb_w)
                                fb[py * fb_w + px] = 0x0000;
                        }
                    }
                }
            }
        }
        x += 8 * scale;
    }
}

std::vector<std::string> wrap(const std::string& text, std::size_t width)
{
    std::vector<std::string> out;
    std::string rest = text;
    while (rest.size() > width)
    {
        std::size_t cut = rest.rfind(' ', width);
        if (cut == std::string::npos || cut == 0) cut = width;
        out.push_back(rest.substr(0, cut));
        rest = rest.substr(cut);
        while (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
    }
    out.push_back(rest);
    return out;
}
} // namespace

void remember_log_line(const std::string& line)
{
    std::string l = line;
    while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
    if (l.empty()) return;
    std::lock_guard<std::mutex> lock(log_mutex);
    log_lines.push_back(l);
    if (log_lines.size() > max_log_lines) log_lines.pop_front();
}

std::vector<std::string> recent_log_lines()
{
    std::lock_guard<std::mutex> lock(log_mutex);
    return {log_lines.begin(), log_lines.end()};
}

void show_message_and_exit(
    rmioc::screen* scr,
    const std::string& title,
    const std::vector<std::string>& lines,
    int timeout_s)
{
    std::cerr << title << "\n";
    for (const auto& l : lines) std::cerr << "  " << l << "\n";

    std::unique_ptr<rmioc::screen> own;
    bool own_input = false;
    if (scr == nullptr)
    {
        own = std::make_unique<rmioc::screen>();
        scr = own.get();
        own_input = true;
    }

    const int w = scr->get_xres();
    const int h = scr->get_yres();
    auto* fb = reinterpret_cast<std::uint16_t*>(scr->get_data());
    for (int i = 0; i < w * h; ++i) fb[i] = 0xFFFF;

    const int margin = 80;
    const int title_scale = 6;
    const int body_scale = 4;
    const std::size_t cols = static_cast<std::size_t>((w - 2 * margin) / (8 * body_scale));
    int y = 160;

    for (const auto& part : wrap(title, static_cast<std::size_t>((w - 2 * margin) / (8 * title_scale))))
    {
        draw_text(fb, w, h, margin, y, title_scale, part);
        y += 8 * title_scale + 24;
    }
    y += 40;

    for (const auto& line : lines)
    {
        if (line.empty()) { y += 8 * body_scale; continue; }
        for (const auto& part : wrap(line, cols))
        {
            if (y > h - 300) break;
            draw_text(fb, w, h, margin, y, body_scale, part);
            y += 8 * body_scale + 16;
        }
    }

    draw_text(fb, w, h, margin, h - 200, body_scale, "Tap anywhere to close.");

    scr->update(REFRESH_MODE_CONTENT, false);
    message_shown = true;

    if (own_input)
    {
        // Nobody else reads this connection's input: watch for a tap here.
        std::thread([scr]() {
            qtfb::ServerMessage msg;
            while (scr->get_connection().pollServerPacket(msg))
            {
                int t = msg.userInput.inputType;
                if (t == INPUT_TOUCH_RELEASE || t == INPUT_PEN_RELEASE
                    || t == INPUT_BTN_PRESS)
                {
                    std::exit(EXIT_FAILURE);
                }
            }
            std::exit(EXIT_FAILURE);
        }).detach();
    }

    std::this_thread::sleep_for(std::chrono::seconds(timeout_s));
    std::exit(EXIT_FAILURE);
}

} // namespace app
