#include "support/ntfs_pipe_transport.h"
#include "support/ntfs_pipe_protocol.h"
#include "support/ntfs_pipe_security.h"
#include <atomic>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>
using namespace winsearch::test_pipe;
int main(int argc, char **argv) {
    const auto name =
        std::wstring(pipe_name) + L"-loopback-" + std::to_wstring(GetCurrentProcessId());
    auto descriptor = security_descriptor(argc == 2 && std::string(argv[1]) == "--runner");
    if (!descriptor) {
        std::cerr << "security descriptor " << GetLastError() << '\n';
        return 1;
    }
    SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
    Handle pipe{CreateNamedPipeW(
        name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1024,
        1024, 5000, &security)};
    LocalFree(descriptor);
    if (pipe.value == INVALID_HANDLE_VALUE)
        return 1;
    std::atomic<bool> passed{true};
    std::thread server([&] {
        for (int i = 0; i < 2; ++i) {
            Handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
            OVERLAPPED op{};
            op.hEvent = event.value;
            DWORD ignored{};
            BOOL connected = ConnectNamedPipe(pipe.value, &op);
            DWORD status = connected ? 0 : GetLastError();
            if (!connected && status != ERROR_PIPE_CONNECTED) {
                SetLastError(status);
                connected = finish(pipe.value, op, FALSE, ignored);
            } else
                connected = TRUE;
            Request request;
            Response response;
            bool ok = connected && transfer(pipe.value, &request, sizeof(request), false);
            if (ok) {
                response.error = valid(request) ? 0 : ERROR_INVALID_PARAMETER;
                ok = transfer(pipe.value, &response, sizeof(response), true) &&
                     acknowledge(pipe.value);
            }
            if (!ok)
                passed = false;
            DisconnectNamedPipe(pipe.value);
        }
    });
    for (int i = 0; i < 2; ++i) {
        Handle client;
        for (int tries = 0; tries < 50; ++tries) {
            client.value =
                CreateFileW(name.c_str(), 0x12019B, 0, nullptr, OPEN_EXISTING,
                            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (client.value != INVALID_HANDLE_VALUE)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (client.value == INVALID_HANDLE_VALUE) {
            passed = false;
            break;
        }
        Request request;
        request.operation = Operation::volume;
        if (i)
            request.version = 9;
        DWORD count{};
        Response response;
        bool ok = WriteFile(client.value, &request, sizeof(request), &count, nullptr) &&
                  count == sizeof(request);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        ok = ok && ReadFile(client.value, &response, sizeof(response), &count, nullptr) &&
             count == sizeof(response);
        ok = ok && response.error == (i ? ERROR_INVALID_PARAMETER : 0);
        uint32_t ack = magic;
        ok = ok && WriteFile(client.value, &ack, sizeof(ack), &count, nullptr) &&
             count == sizeof(ack);
        if (!ok)
            passed = false;
    }
    server.join();
    if (!passed)
        std::cerr << "loopback delayed read/reconnect failed\n";
    return passed ? 0 : 1;
}
