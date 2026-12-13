#include "../../../user/sdk.h"
#include "../../../user/fs_client.h"
static_assert(sizeof(void*) == 4, "client probe is freestanding i386");
// Compile all session paths using the actual native SDK transport, not a mock.
int client_probe(sino::fs_client::Session& session, sino::fs_client::Memory memory,
                 char* line, u32& length, u32& cursor) {
  sino::file_v2::NativeTransport transport;
  sino::file_v2::Client<sino::file_v2::NativeTransport> client(transport);
  int status = session.initialize(1, memory);
  status += session.change_directory(client, "."); status += session.back(client);
  status += session.scan(client, ".", [&](int directory, const sino::directory_v2::EntryView& entry) {
    FileStatV2 stat{}; return sino::fs_client::stat_child(client, directory, entry, stat);
  }, FS_READ | FS_LOOKUP | FS_ENUM);
  sino::fs_client::Completion completion;
  status += session.complete(client, ".", "", completion);
  status += session.apply_completion(line, 1024, length, cursor, 0, length);
  session.release(); return status;
}
