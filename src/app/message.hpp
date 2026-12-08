#ifndef APP_MESSAGE_HPP
#define APP_MESSAGE_HPP

#include <atomic>
#include <string>
#include <vector>

namespace rmioc { class screen; }

namespace app
{

/** Set while an error message is on screen: a tap then closes VNSee. */
extern std::atomic<bool> message_shown;

/** Last few messages logged by libvncclient, for the error screen. */
void remember_log_line(const std::string& line);
std::vector<std::string> recent_log_lines();

/** Where the password is read from (VNSEE_PASSWORD_FILE or the default). */
std::string password_file_path();

/**
 * Draw a message on the tablet's screen (black text on white, native
 * resolution): a title, then lines of text, wrapped to the screen's width.
 *
 * @param scr Screen to draw on; if null, a new native-size QTFB
 * connection is opened (for errors before the framebuffer existed).
 * Then wait until the user taps (or presses power), or `timeout_s`
 * seconds pass, and exit with code 1.
 */
[[noreturn]] void show_message_and_exit(
    rmioc::screen* scr,
    const std::string& title,
    const std::vector<std::string>& lines,
    int timeout_s = 120
);

} // namespace app

#endif // APP_MESSAGE_HPP
