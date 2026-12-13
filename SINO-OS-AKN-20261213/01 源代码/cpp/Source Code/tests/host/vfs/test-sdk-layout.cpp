#include "../../../user/sdk.h"
static_assert(sizeof(void*) == 4, "SDK probe is i386");
static_assert(sizeof(FileIo) == 12 && sizeof(FileStat) == 32 && sizeof(StageSpec) == 8 && sizeof(CommitInfo) == 32, "v1 retained");
static_assert(sizeof(FileIoV2) == 32 && sizeof(FileStatV2) == 56 && sizeof(StageSpecV2) == 32 && sizeof(CommitInfoV2) == 56);
int sdk_layout_probe(int directory, int file, const char* path, void* data, FileStatV2* stat, CommitInfoV2* commit, DirPageV2* page) {
  int result = OpenAtV2(directory, path, FS_READ);
  result += FileReadAtV2(file, 0x100000000ull, data, 1);
  result += FileWriteAtV2(file, 0x200000000ull, data, 1);
  result += FileAppendV2(file, data, 1);
  result += FileGetStatV2(file, stat);
  result += DirectoryReadV2(directory, page);
  result += FileStageV2(directory, path, file, 0x300000000ull);
  result += FilePublishV2(file, commit);
  return result + FileCommitV2(file, commit);
}
