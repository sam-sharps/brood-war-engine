#pragma once

#include "CascLib.h"
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>

class InstalledGameData {
    HANDLE storage = nullptr;

public:
    explicit InstalledGameData(const char* directory) {
        if (!CascOpenStorage(directory, 0, &storage))
            throw std::runtime_error(std::string("Cannot open StarCraft installation: ") + directory);
    }

    InstalledGameData(const InstalledGameData&) = delete;
    InstalledGameData& operator=(const InstalledGameData&) = delete;
    ~InstalledGameData() { CascCloseStorage(storage); }

    template<class Buffer, class Name>
    void operator()(Buffer& output, const Name& path) const {
        HANDLE raw = nullptr;
        if (!CascOpenFile(storage, path.c_str(), 0, CASC_OPEN_BY_NAME, &raw))
            throw std::runtime_error(std::string("Cannot open installed asset: ") + path.c_str());
        std::unique_ptr<void, decltype(&CascCloseFile)> file(raw, &CascCloseFile);
        ULONGLONG size = 0;
        if (!CascGetFileSize64(file.get(), &size) || size > std::numeric_limits<DWORD>::max())
            throw std::runtime_error(std::string("Cannot size installed asset: ") + path.c_str());
        output.resize(static_cast<size_t>(size));
        DWORD count = 0;
        if (size && (!CascReadFile(file.get(), output.data(), static_cast<DWORD>(size), &count) || count != size))
            throw std::runtime_error(std::string("Cannot read installed asset: ") + path.c_str());
    }
};
