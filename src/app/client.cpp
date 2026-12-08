#include "client.hpp"
#include "../log.hpp"
#include "message.hpp"
#include <fstream>
#include <string>
#include "qtfb-client.h"
#include <algorithm>
#include <bitset>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <vector>
#include <poll.h>
#include <rfb/rfbclient.h>
#include <unistd.h>
#include <thread>
// IWYU pragma: no_include <type_traits>

/** Custom log printer for the VNC client library.  */
// NOLINTNEXTLINE(cert-dcl50-cpp): Need to use a vararg function for C compat
void vnc_client_log(const char* format, ...)
{
    va_list args;

    // ↓ Use of C library
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg,hicpp-no-array-decay)
    va_start(args, format);

    // Use a copy of args to compute required buffer size because vsnprintf
    // consumes the va_list.
    va_list args_copy;
    va_copy(args_copy, args);

    // NOLINTNEXTLINE(hicpp-no-array-decay): Use of C library
    ssize_t buffer_size = vsnprintf(nullptr, 0, format, args_copy);
    va_end(args_copy);

    std::vector<char> buffer(buffer_size + 1);

    // NOLINTNEXTLINE(hicpp-no-array-decay): Use of C library
    vsnprintf(buffer.data(), buffer.size(), format, args);

    vnsee::log::print("VNC message") << buffer.data();
    app::remember_log_line(buffer.data());

    // NOLINTNEXTLINE(hicpp-no-array-decay): Use of C library
    va_end(args);
}

namespace app
{

auto password_file_path() -> std::string
{
    const char* path = std::getenv("VNSEE_PASSWORD_FILE");
    return (path != nullptr && *path != '\0')
        ? std::string{path} : std::string{"/home/root/.config/vnsee/password"};
}

auto read_password_file() -> std::string
{
    std::ifstream file{password_file_path()};
    if (!file)
    {
        rfbClientLog("No password file at %s\n", password_file_path().c_str());
        return {};
    }
    std::string pw;
    std::getline(file, pw);
    while (!pw.empty() && (pw.back() == '\r' || pw.back() == '\n'))
    {
        pw.pop_back();
    }
    if (pw.empty())
    {
        rfbClientLog("The password file %s is empty\n", password_file_path().c_str());
    }
    return pw;
}

using namespace std::placeholders;

client::client(const char* ip, int port, const char* password, rmioc::device_request& request)
: vnc_client(rfbGetClient(0, 0, 0))
{
    // Initialize the member screen_handler (avoid shadowing a local variable).
    this->screen_handler = std::make_unique<screen>(*this, vnc_client);

    auto virtualkeyboard_callback = [this](int keyCode, bool down)
    {
        this->send_virtual_key_press(keyCode, down);
    };

    // Initialize the member virtualkeyboard_handler (avoid shadowing a local variable).
    this->virtualkeyboard_handler = std::make_unique<virtualkeyboard>(*this->screen_handler, virtualkeyboard_callback);

    // Initialize the member touch_handler (avoid shadowing a local variable).
    this->buttons_handler = std::make_unique<buttons>(*this);

    auto button_callback = [this](int x, int y, MouseButton button)
    {
        this->send_button_press(x, y, button);
    };

    // Initialize the member touch_handler (avoid shadowing a local variable).
    this->touch_handler = std::make_unique<touch>(*this->screen_handler, button_callback);

    rfbClientLog = vnc_client_log;
    rfbClientErr = vnc_client_log;

    // ↓ Use of C library
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory,cppcoreguidelines-no-malloc)
    free(this->vnc_client->serverHost);
    this->vnc_client->serverHost = strdup(ip);
    this->vnc_client->serverPort = port;

    // Credentials. A password given on the command line is used for classic
    // VNC auth. Otherwise the password is read, when the server asks for
    // one, from VNSEE_PASSWORD_FILE (default
    // /home/root/.config/vnsee/password, kept root-only), and the user name
    // for Apple Remote Desktop auth from VNSEE_USER. The password is never
    // logged.
    static std::string staticPassword;
    staticPassword = password;

    this->vnc_client->GetPassword = [](rfbClient*) -> char*
    {
        std::string pw = staticPassword.empty()
            ? read_password_file() : staticPassword;
        if (pw.empty())
        {
            return nullptr;
        }
        // Freed by libvncclient after use.
        return strdup(pw.c_str());
    };

    this->vnc_client->GetCredential = [](rfbClient*, int type) -> rfbCredential*
    {
        if (type != rfbCredentialTypeUser)
        {
            rfbClientLog("The server asked for a kind of credential VNSee does not have (type %d)\n", type);
            return nullptr;
        }
        const char* user = std::getenv("VNSEE_USER");
        if (user == nullptr || *user == '\0')
        {
            rfbClientLog("The server wants a user name and password: set VNSEE_USER in the AppLoad manifest\n");
            return nullptr;
        }
        std::string pw = staticPassword.empty()
            ? read_password_file() : staticPassword;
        if (pw.empty())
        {
            return nullptr;
        }
        // NOLINTNEXTLINE(cppcoreguidelines-no-malloc): freed by libvncclient
        auto* cred = static_cast<rfbCredential*>(calloc(1, sizeof(rfbCredential)));
        cred->userCredential.username = strdup(user);
        cred->userCredential.password = strdup(pw.c_str());
        return cred;
    };

    if (rfbInitClient(this->vnc_client, nullptr, nullptr) == 0)
    {
        throw std::runtime_error{"Failed to initialize VNC connection"};
    }

    this->poll_vnc = this->polled_fds.size();
    this->polled_fds.push_back(pollfd{
        /* fd = */ this->vnc_client->sock,
        /* events = */ POLLIN,
        /* revents = */ 0
    });
}

client::~client()
{
    rfbClientCleanup(this->vnc_client);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
auto client::event_loop() -> bool
{
    // Maximum time to wait before timeout in the next poll
    long timeout = -1;

    // Flag used for quitting the event loop
    bool quit = false;

    auto handle_status = [&timeout, &quit](const event_loop_status& st)
    {
        if (st.quit)
        {
            quit = true;
        }
        else
        {
            if (timeout == -1)
            {
                timeout = st.timeout;
            }
            else if (st.timeout != -1)
            {
                timeout = std::min(timeout, st.timeout);
            }
        }
    };

    // Wait for events from the VNC server or from device inputs
    while (!quit)
    {
        while (poll(
                    this->polled_fds.data(),
                    this->polled_fds.size(),
                    static_cast<int>(timeout)) == -1)
        {
            if (errno != EAGAIN)
            {
                throw std::system_error(
                    errno,
                    std::generic_category(),
                    "(client::event_loop) Wait for message"
                );
            }
        }

        timeout = -1;

        // NOLINTNEXTLINE(hicpp-signed-bitwise): Use of C library
        if ((polled_fds[this->poll_vnc].revents & POLLIN) != 0)
        {
            if (HandleRFBServerMessage(this->vnc_client) == 0)
            {
                return false;
            }
        }

        handle_status(this->screen_handler->event_loop());
    }

    return true;
}

void client::send_button_press(
    int x, int y,
    MouseButton button
)
{
    this->screen_handler->map_touch(x, y);

    auto button_flag = static_cast<std::uint8_t>(button);
    constexpr auto bits = 8 * sizeof(button_flag);

    vnsee::log::print("Button press")
        << x << 'x' << y << " (button mask: "
        << std::setfill('0') << std::setw(bits)
        << std::bitset<bits>(button_flag) << ")\n";

    SendPointerEvent(this->vnc_client, x, y, button_flag);
}

void client::send_virtual_key_press(
    int keyCode, bool down
)
{
    vnsee::log::print("Virtual key press")
        << keyCode << "\n";

    SendKeyEvent(this->vnc_client, keyCode, down);
}

rmioc::screen* client::fetch()
{
    if(device)
        return device->get_screen();
    else
        return NULL;
}

void client::create(std::optional<rmioc::screen_request_parameters> customResolution)
{
    // if we already have a framebuffer, close it first.
    if(device)
    {
        // destroying the device destroys the connection, which instructs the framebuffer server to close the socket
        device = NULL;
        // closing the QTFB connection should eventually stop the waiting input thread
        input_thread->join();
    }

    device = std::make_unique<rmioc::device>(rmioc::device::detect(device_request, customResolution));
    auto& screen_device = *device->get_screen();

    // create a pointer to the screen device and capture it by value in the lambda.
    {
        auto* device_ptr = device.get();
        auto* screen_ptr = this->screen_handler.get();
        auto* touch_ptr = this->touch_handler.get();
        auto* virtualkeyboard_ptr = this->virtualkeyboard_handler.get();
        auto* buttons_ptr = this->buttons_handler.get();

        input_thread = std::make_unique<std::thread>([device_ptr, screen_ptr, touch_ptr, virtualkeyboard_ptr, buttons_ptr]() {
            qtfb::ServerMessage externalMessage;
            bool alive = true;
            while (alive = device_ptr->get_screen()->get_connection().pollServerPacket(externalMessage)) {

                if (externalMessage.userInput.inputType == INPUT_TOUCH_PRESS || externalMessage.userInput.inputType == INPUT_TOUCH_UPDATE || externalMessage.userInput.inputType == INPUT_TOUCH_RELEASE || externalMessage.userInput.inputType == INPUT_PEN_PRESS || externalMessage.userInput.inputType == INPUT_PEN_UPDATE || externalMessage.userInput.inputType == INPUT_PEN_RELEASE) {
                    touch_ptr->handle_event(
                        externalMessage.userInput.inputType,
                        externalMessage.userInput.x,
                        externalMessage.userInput.y
                    );
                }

                if (externalMessage.userInput.inputType == INPUT_VKB_PRESS || externalMessage.userInput.inputType == INPUT_VKB_RELEASE) {
                    virtualkeyboard_ptr->handle_event(
                        externalMessage.userInput.inputType,
                        externalMessage.userInput.x
                    );
                }

                if (externalMessage.userInput.inputType == INPUT_BTN_PRESS || externalMessage.userInput.inputType == INPUT_BTN_RELEASE) {
                    buttons_ptr->handle_event(
                        externalMessage.userInput.inputType,
                        externalMessage.userInput.x
                    );
                }
            }
        });
    }
}

} // namespace app
