#include <windows.h>
#include <cstdio>
#include <cstdlib>

struct entry_s;
#include "MemPool_ex.h"

static void Check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s (win32=%lu)\n", what, GetLastError());
        std::exit(1);
    }
}

int main() {
    constexpr size_t limit = 65536;
    auto* pool = MemPool_Create(limit, sizeof(size_t), mpbs_maximum);
    Check(pool && pool->nMax > 0 && pool->nMax < limit, "small initial batch");
    Check(!MemPool_GetAddressFromIndex(pool, limit), "uncommitted handle rejected");
    MEMORY_BASIC_INFORMATION region{};
    Check(VirtualQuery(pool->pBase, &region, sizeof(region)) && region.State == MEM_COMMIT &&
          region.RegionSize < limit * pool->nBlockSize, "only first batch committed");
    for (size_t i = 1; i <= limit; ++i) {
        auto* slot = static_cast<size_t*>(MemPool_Alloc(pool, TRUE));
        Check(slot && !*slot && MemPool_GetIndexFromAddrsss(pool, slot) == i, "batch growth");
        *slot = i;
    }
    Check(!MemPool_Alloc(pool, FALSE), "capacity preserved");
    for (size_t i = 1; i <= limit; ++i) {
        auto* slot = static_cast<size_t*>(MemPool_GetAddressFromIndex(pool, i));
        Check(slot && *slot == i && MemPool_AddressIsUsed(slot), "stable addresses");
        Check(MemPool_Free(pool, slot), "release slot");
    }
    auto* reused = static_cast<size_t*>(MemPool_Alloc(pool, TRUE));
    Check(reused && !*reused && MemPool_GetIndexFromAddrsss(pool, reused) == limit, "reuse");
    Check(MemPool_Destroy(pool), "destroy fixed pool");

    auto* messages = MemPool_Create(2, sizeof(size_t), 0);
    Check(messages && MemPool_Alloc(messages, FALSE) && MemPool_Alloc(messages, FALSE) &&
          MemPool_Alloc(messages, FALSE), "message pool retains overflow support");
    Check(MemPool_Destroy(messages), "destroy message pool");
}
