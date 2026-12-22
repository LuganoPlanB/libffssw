// Test-only, manually launched broker for one designated disposable volume.
// No project DLLs, commands, filesystem writes, services, or dynamic code loading.
#define NOMINMAX
#include "support/ntfs_pipe_protocol.h"
#include "support/ntfs_pipe_security.h"
#include "support/ntfs_pipe_transport.h"
#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <sddl.h>
#include <string>
#include <vector>
#include <windows.h>
#include <winioctl.h>
using namespace winsearch::test_pipe;
static DWORD control(HANDLE volume, DWORD code, void *input, DWORD input_size, void *output,
                     DWORD output_size, DWORD &count) {
    if (DeviceIoControl(volume, code, input, input_size, output, output_size, &count, nullptr))
        return 0;
    return GetLastError();
}
int wmain(int argc, wchar_t **argv) {
    const bool allow_runner = argc == 3 && std::wstring(argv[2]) == L"--allow-fixture-runner";
    if (argc != 2 && !allow_runner) {
        std::wcerr << L"Usage: ntfs_test_daemon EXPECTED_D_VOLUME_GUID [--allow-fixture-runner]\n";
        return 2;
    }
    wchar_t actual[MAX_PATH]{};
    if (!GetVolumeNameForVolumeMountPointW(L"D:\\", actual, MAX_PATH) ||
        std::wstring(actual) != argv[1]) {
        std::wcerr << L"D: GUID mismatch\n";
        return 3;
    }
    // Open by the verified GUID, so a later drive-letter remap cannot redirect requests.
    std::wstring volume_path(actual);
    volume_path.pop_back();
    Handle volume{CreateFileW(volume_path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, 0, nullptr)};
    if (volume.value == INVALID_HANDLE_VALUE) {
        std::cerr << "volume open " << GetLastError() << '\n';
        return 3;
    }
    NTFS_VOLUME_DATA_BUFFER info{};
    DWORD count{};
    auto failure =
        control(volume.value, FSCTL_GET_NTFS_VOLUME_DATA, nullptr, 0, &info, sizeof(info), count);
    if (failure || count != sizeof(info)) {
        std::cerr << "NTFS check " << failure << '\n';
        return 3;
    }
    auto descriptor = security_descriptor(allow_runner);
    if (!descriptor)
        return 3;
    if (allow_runner)
        std::wcerr
            << L"Sharing disposable D: metadata with local CodexSandboxOffline test runner.\n";
    SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
    Handle pipe{CreateNamedPipeW(
        pipe_name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
        capacity + sizeof(Response), sizeof(Request), 5000, &security)};
    LocalFree(descriptor);
    if (pipe.value == INVALID_HANDLE_VALUE) {
        std::cerr << "pipe create " << GetLastError() << '\n';
        return 3;
    }
    std::wcout << L"READY read-only D: " << actual << L" serial="
               << info.VolumeSerialNumber.QuadPart << std::endl;
    std::array<std::byte, capacity + sizeof(Response)> output{};
    while (true) {
        Handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        if (!event.value)
            return 3;
        OVERLAPPED operation{};
        operation.hEvent = event.value;
        BOOL connected = ConnectNamedPipe(pipe.value, &operation);
        DWORD status = connected ? ERROR_SUCCESS : GetLastError();
        if (status == ERROR_IO_PENDING) {
            // Idle shutdown after two hours; individual requests have five-second deadlines.
            if (WaitForSingleObject(event.value, 7200000) != WAIT_OBJECT_0) {
                CancelIoEx(pipe.value, &operation);
                WaitForSingleObject(event.value, INFINITE);
                return 0;
            }
            DWORD ignored{};
            connected = GetOverlappedResult(pipe.value, &operation, &ignored, FALSE);
        } else
            connected = connected || status == ERROR_PIPE_CONNECTED;
        if (!connected)
            return 3;
        Request request{};
        Response response{};
        bool stop = false;
        if (!transfer(pipe.value, &request, sizeof(request), false)) {
            DisconnectNamedPipe(pipe.value);
            continue;
        }
        DWORD result = ERROR_INVALID_PARAMETER, bytes{};
        void *body = output.data() + sizeof(Response);
        if (valid(request)) {
            switch (request.operation) {
            case Operation::volume:
                result = control(volume.value, FSCTL_GET_NTFS_VOLUME_DATA, nullptr, 0, body,
                                 sizeof(NTFS_VOLUME_DATA_BUFFER), bytes);
                break;
            case Operation::journal:
                result = control(volume.value, FSCTL_QUERY_USN_JOURNAL, nullptr, 0, body,
                                 sizeof(USN_JOURNAL_DATA_V0), bytes);
                break;
            case Operation::enumerate: {
                MFT_ENUM_DATA_V0 input{};
                input.StartFileReferenceNumber = request.cursor;
                input.HighUsn = std::numeric_limits<int64_t>::max();
                result = control(volume.value, FSCTL_ENUM_USN_DATA, &input, sizeof(input), body,
                                 capacity, bytes);
                break;
            }
            case Operation::read: {
                USN_JOURNAL_DATA_V0 journal{};
                DWORD journal_bytes{};
                result = control(volume.value, FSCTL_QUERY_USN_JOURNAL, nullptr, 0, &journal,
                                 sizeof(journal), journal_bytes);
                if (result)
                    break;
                if (journal_bytes != sizeof(journal) ||
                    request.journal_id != journal.UsnJournalID ||
                    request.cursor < static_cast<uint64_t>(journal.FirstUsn) ||
                    request.cursor < static_cast<uint64_t>(journal.LowestValidUsn) ||
                    request.cursor > static_cast<uint64_t>(journal.NextUsn)) {
                    result = ERROR_JOURNAL_ENTRY_DELETED;
                    break;
                }
                READ_USN_JOURNAL_DATA_V0 input{};
                input.StartUsn = static_cast<USN>(request.cursor);
                input.ReasonMask = MAXDWORD;
                input.UsnJournalID = journal.UsnJournalID;
                // Timeout and BytesToWaitFor remain zero: never wait for journal activity.
                result = control(volume.value, FSCTL_READ_USN_JOURNAL, &input, sizeof(input), body,
                                 capacity, bytes);
                break;
            }
            case Operation::stop:
                result = 0;
                stop = true;
                break;
            }
        }
        response.error = result;
        response.size = result ? 0 : bytes;
        if (response.size > capacity)
            return 3;
        std::memcpy(output.data(), &response, sizeof(response));
        if (transfer(pipe.value, output.data(), sizeof(response) + response.size, true))
            acknowledge(
                pipe.value); // Bounded ACK keeps buffered data alive until client consumes it.
        DisconnectNamedPipe(pipe.value);
        if (stop)
            return 0;
    }
}
