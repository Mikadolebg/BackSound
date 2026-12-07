#include "refresh.h"

void refresh_changed(struct refresh* r, long long now_ms, uint64_t signature)
{
    r->pending = 1;
    r->due_ms = now_ms + REFRESH_SETTLE_MS;
    r->signature = signature;
}

int refresh_check_due(const struct refresh* r, long long now_ms)
{
    return r->pending && now_ms >= r->due_ms;
}

int refresh_settled(struct refresh* r, long long now_ms, uint64_t signature)
{
    if(signature == r->signature)
    {
        r->pending = 0;
        return 1;
    }
    refresh_changed(r, now_ms, signature);
    return 0;
}
