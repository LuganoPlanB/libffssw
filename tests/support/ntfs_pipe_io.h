#pragma once
#include "ntfs_pipe_protocol.h"
#include "ntfs_pipe_transport.h"
#include "windows/ntfs/volume.h"
#include <array>
#include <cstring>
namespace winsearch::test_pipe {
class PipeIo final : public ntfs::Io {
  public:
    std::expected<HANDLE, ntfs::Error> open(wchar_t drive) override {
        if (drive != L'D')
            return std::unexpected(ntfs::Error{ntfs::Code::invalid_argument});
        return reinterpret_cast<HANDLE>(1);
    }
    void close(HANDLE) noexcept override {}
    static std::expected<size_t, ntfs::Error> transact(Request request, std::span<std::byte> out) {
        Handle pipe;
        for (int tries = 0; tries < 50; ++tries) {
            pipe.value = CreateFileW(
                pipe_name, 0x12019B, 0, nullptr, OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (pipe.value != INVALID_HANDLE_VALUE)
                break;
            auto error = GetLastError();
            if (error != ERROR_PIPE_BUSY)
                return std::unexpected(ntfs::Error{ntfs::Code::io, error});
            WaitNamedPipeW(pipe_name, 100);
        }
        if (pipe.value == INVALID_HANDLE_VALUE)
            return std::unexpected(ntfs::Error{ntfs::Code::io, ERROR_PIPE_BUSY});
        DWORD mode = PIPE_READMODE_MESSAGE;
        if (!SetNamedPipeHandleState(pipe.value, &mode, nullptr, nullptr))
            return std::unexpected(ntfs::Error{ntfs::Code::io, GetLastError()});
        if (!transfer(pipe.value, &request, sizeof(request), true))
            return std::unexpected(ntfs::Error{ntfs::Code::io, ERROR_BROKEN_PIPE});
        std::array<std::byte, capacity + sizeof(Response)> data;
        Handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        OVERLAPPED operation{};
        operation.hEvent = event.value;
        DWORD count{};
        if (!event.value)
            return std::unexpected(ntfs::Error{ntfs::Code::io, GetLastError()});
        BOOL immediate =
            ReadFile(pipe.value, data.data(), static_cast<DWORD>(data.size()), &count, &operation);
        if (!finish(pipe.value, operation, immediate, count))
            return std::unexpected(ntfs::Error{ntfs::Code::io, ERROR_BROKEN_PIPE});
        uint32_t ack = magic;
        if (!transfer(pipe.value, &ack, sizeof(ack), true))
            return std::unexpected(ntfs::Error{ntfs::Code::io, ERROR_BROKEN_PIPE});
        if (count < sizeof(Response))
            return std::unexpected(ntfs::Error{ntfs::Code::malformed});
        Response response;
        std::memcpy(&response, data.data(), sizeof(response));
        if (response.tag != magic || response.version != 1 || response.size > out.size() ||
            response.size != count - sizeof(Response) || (response.error && response.size))
            return std::unexpected(ntfs::Error{ntfs::Code::malformed});
        if (response.error) {
            auto code = response.error == ERROR_HANDLE_EOF      ? ntfs::Code::end
                        : response.error == ERROR_ACCESS_DENIED ? ntfs::Code::access_denied
                        : (response.error == ERROR_NOT_SUPPORTED ||
                           response.error == ERROR_INVALID_FUNCTION)
                            ? ntfs::Code::unsupported
                            : ntfs::Code::io;
            return std::unexpected(ntfs::Error{code, response.error});
        }
        if (response.size)
            std::memcpy(out.data(), data.data() + sizeof(Response), response.size);
        return response.size;
    }
    std::expected<size_t, ntfs::Error> control(HANDLE, DWORD code, std::span<const std::byte> input,
                                               std::span<std::byte> out) override {
        Request request;
        switch (code) {
        case FSCTL_GET_NTFS_VOLUME_DATA:
            if (!input.empty())
                return std::unexpected(ntfs::Error{ntfs::Code::invalid_argument});
            request.operation = Operation::volume;
            break;
        case FSCTL_QUERY_USN_JOURNAL:
            if (!input.empty())
                return std::unexpected(ntfs::Error{ntfs::Code::invalid_argument});
            request.operation = Operation::journal;
            break;
        case FSCTL_ENUM_USN_DATA: {
            if (input.size() != sizeof(MFT_ENUM_DATA_V0))
                return std::unexpected(ntfs::Error{ntfs::Code::invalid_argument});
            MFT_ENUM_DATA_V0 value;
            std::memcpy(&value, input.data(), sizeof(value));
            request.operation = Operation::enumerate;
            request.cursor = value.StartFileReferenceNumber;
            break;
        }
        case FSCTL_READ_USN_JOURNAL: {
            if (input.size() != sizeof(READ_USN_JOURNAL_DATA_V0))
                return std::unexpected(ntfs::Error{ntfs::Code::invalid_argument});
            READ_USN_JOURNAL_DATA_V0 value;
            std::memcpy(&value, input.data(), sizeof(value));
            request.operation = Operation::read;
            request.cursor = value.StartUsn;
            request.journal_id = value.UsnJournalID;
            break;
        }
        default:
            return std::unexpected(ntfs::Error{ntfs::Code::unsupported});
        }
        return transact(request, out);
    }
};
} // namespace winsearch::test_pipe
