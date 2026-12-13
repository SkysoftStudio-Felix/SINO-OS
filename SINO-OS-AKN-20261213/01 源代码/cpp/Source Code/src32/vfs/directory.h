#ifndef SINO_VFS_DIRECTORY_H
#define SINO_VFS_DIRECTORY_H
#include "request.h"
#include "../api.h"

namespace vfs {
// Copied wire input / prepared output only. No user access or backend work.
Status decode_directory_request(const RequestInput&, const void* copied_header, RequestSpec& empty_output);
void encode_directory_result(const RequestOutcome&, void* prepared_header, u32 bytes);
// One production encoder, used by execute_request. Output data can change on
// error; progress is assigned only on success. No load/stat/ref per entry.
Status read_directory(const NodeRef&, u64 cursor, void* prepared_data, u32 capacity, DirectoryProgress&);
}
#endif
