#include "check.h"
#include "refresh.h"

/* app/refresh.c: a change is scanned once the folders hold still. */

int main(void)
{
    struct refresh r = {0};
    CHECK(!refresh_check_due(&r, 0)); /* nothing reported */

    /* A file appears, then grows for two checks (a copy), then holds. */
    refresh_changed(&r, 1000, 1);
    CHECK(!refresh_check_due(&r, 1999));
    CHECK(refresh_check_due(&r, 2000));
    CHECK(!refresh_settled(&r, 2000, 2));
    CHECK(!refresh_check_due(&r, 2999));
    CHECK(refresh_check_due(&r, 3000));
    CHECK(!refresh_settled(&r, 3000, 3));
    CHECK(refresh_check_due(&r, 4000));
    CHECK(refresh_settled(&r, 4000, 3));
    CHECK(!refresh_check_due(&r, 100000)); /* done: nothing more */

    /* A second report during the delay pushes the check back. */
    refresh_changed(&r, 5000, 7);
    refresh_changed(&r, 5800, 8);
    CHECK(!refresh_check_due(&r, 6000));
    CHECK(refresh_check_due(&r, 6800));
    CHECK(refresh_settled(&r, 6800, 8));

    return check_report("test_refresh");
}
