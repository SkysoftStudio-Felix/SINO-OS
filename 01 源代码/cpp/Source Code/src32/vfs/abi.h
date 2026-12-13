#ifndef SINO_VFS_ABI_H
#define SINO_VFS_ABI_H
#include "request.h"
#include "../api.h"
namespace vfs {
enum class RequestLayout : u32 { Shared, Legacy, V2 };
// Parameter-only selection, BEFORE touching a user header. Shared operations
// retain their old layout; the new core does not decode the Legacy branch.
Status request_layout(RequestKind, u32 parameter_bytes, RequestLayout&);
Status file_request(u32 syscall, u32 a, u32 b, u32 c, RequestInput&, RequestLayout&);
Status decode_file_request(const RequestInput&, const void* copied_header, RequestSpec&);
void encode_file_result(RequestKind, const RequestOutcome&, void* prepared_output, u32 bytes);
i32 file_result(RequestKind, const RequestOutcome&);
}
#endif
