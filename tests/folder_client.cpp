#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
namespace fs = std::filesystem;
void check(bool value, int line) {
    if (!value) throw std::runtime_error("folder_client failure at line " + std::to_string(line));
}
#define CHECK(value) check(bool(value), __LINE__)
struct Handle {
    HANDLE value{INVALID_HANDLE_VALUE};
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle(const Handle&) = delete;
    explicit Handle(HANDLE handle) : value(handle) {}
};
struct Cleanup {
    fs::path path;
    ~Cleanup() { std::error_code error; fs::remove_all(path, error); }
};
std::string read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}
struct Result { DWORD exit; std::string output, error; };
Result run(const std::wstring& executable, const fs::path& temp,
           const std::wstring& args, bool bad_output = false, bool bad_error = false) {
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    const auto stdout_path = temp / L"stdout.txt";
    const auto stderr_path = temp / L"stderr.txt";
    { std::ofstream(stdout_path).close(); std::ofstream(stderr_path).close(); }
    Handle output(CreateFileW(stdout_path.c_str(), bad_output ? GENERIC_READ : GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    Handle error(CreateFileW(stderr_path.c_str(), bad_error ? GENERIC_READ : GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    CHECK(output.value != INVALID_HANDLE_VALUE && error.value != INVALID_HANDLE_VALUE && input.value != INVALID_HANDLE_VALUE);
    STARTUPINFOW startup{}; startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input.value; startup.hStdOutput = output.value; startup.hStdError = error.value;
    PROCESS_INFORMATION process{};
    std::wstring command = L"\"" + executable + L"\" " + args;
    CHECK(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, temp.c_str(), &startup, &process));
    Handle child(process.hProcess), thread(process.hThread);
    if (WaitForSingleObject(child.value, 10000) != WAIT_OBJECT_0) {
        TerminateProcess(child.value, 99); WaitForSingleObject(child.value, 1000);
        CHECK(false);
    }
    DWORD exit{}; CHECK(GetExitCodeProcess(child.value, &exit));
    return {exit, read(stdout_path), read(stderr_path)};
}
int wmain(int argc, wchar_t** argv) {
    try {
        CHECK(argc == 3);
        const auto temp = fs::current_path() / (L"folder-client-" + std::to_wstring(GetCurrentProcessId()));
        CHECK(fs::create_directory(temp));
        Cleanup cleanup{temp};
        const auto root = temp / L"root with spaces";
        CHECK(fs::create_directory(root));
        CHECK(fs::create_directory(root / L"nested space"));
        for (const auto* name : {L"a.txt", L"b.txt", L"c.txt", L"\u03a9.txt"}) {
            std::ofstream(root / name) << "fixture";
        }
        std::ofstream(root / L"nested space" / L"d.txt") << "fixture";
        auto args = L"\"" + root.wstring() + L"\" \".txt\"";
        auto result = run(argv[1], temp, args);
        CHECK(result.exit == 0 && result.error.empty());
        CHECK(result.output == "a.txt\nb.txt\nc.txt\nnested space\\d.txt\n\xCE\xA9.txt\n");
        result = run(argv[1], temp, L"\"" + root.wstring() + L"\" \"no hits\"");
        CHECK(result.exit == 0 && result.output.empty() && result.error.empty());
        result = run(argv[1], temp, L"\"" + (temp / L"missing").wstring() + L"\" \"a\"");
        CHECK(result.exit == 1 && result.output.empty() && !result.error.empty());
        result = run(argv[1], temp, L"");
        CHECK(result.exit == 2 && result.output.empty() && result.error.find("Usage:") != std::string::npos);
        result = run(argv[1], temp, args, true);
        CHECK(result.exit == 1 && result.error.find("stdout") != std::string::npos);
        result = run(argv[1], temp, L"", false, true);
        CHECK(result.exit == 1);

        const auto reuse = temp / L"reuse";
        CHECK(fs::create_directory(reuse));
        std::string expected;
        for (int i = 0; i < 130; ++i) {
            const auto digits = std::to_string(1000 + i);
            std::wstring name(digits.begin(), digits.end());
            if (i == 1) name += L"-longer-\u03a9";
            std::ofstream(reuse / (name + L".txt")) << "fixture";
            expected += digits;
            if (i == 1) expected += "-longer-\xCE\xA9";
            expected += ".txt\n";
        }
        result = run(argv[2], temp, L"\"" + reuse.wstring() + L"\" \".txt\"");
        if (result.exit != 0) std::cerr << result.error;
        CHECK(result.exit == 0 && result.output == expected && result.error.empty());
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
