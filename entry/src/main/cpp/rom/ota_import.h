#pragma once

#include <string>

namespace andvm {

struct RomImportStatus {
    bool running = false;
    bool done = false;
    bool ok = false;
    bool cancelled = false;
    int percent = 0;
    std::string stage;
    std::string message;
};

// Starts an asynchronous import of an OTA package (ZIP with payload.bin,
// payload.bin directly, or a ZIP with partition images) into a raw GPT Android
// system disk written to outputFd.  The caller keeps both descriptors open
// until the reported status has done == true.
bool startImport(int sourceFd, int outputFd, std::string& error);

// Blocking variant used by host tests.
bool importSync(int sourceFd, int outputFd, std::string& error);

RomImportStatus status();
void cancelImport();

// Synchronous single-file XZ decompression (used for .img.xz if needed).
bool decompressXzFd(int sourceFd, int outputFd, std::string& error);

}  // namespace andvm
