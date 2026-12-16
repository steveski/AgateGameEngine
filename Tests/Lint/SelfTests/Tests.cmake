# The self-tests of scripts that no other lint directory registers (docs/Design/Testing.md §18: a "Lint: <Script>
# self-test" for every script): WP 2.0's Scripts/Vendor.py, offline against its local fixtures (docs/Dependencies.md
# §7.2), and Scripts/OnyxJSON.py, the canonical writer and strict reader of every script (Testing.md §10.2); and
# 3.amend-4's Scripts/PromoteFixtures.py, which copies generated fixtures into the tree (Testing.md §3), proving every
# refusal and the copy in scratch repositories inside the build tree.
ox_add_script_test(NAME "Lint: Vendor self-test" LABEL lint SCRIPT Scripts/Vendor.py ARGS --self-test)
ox_add_script_test(NAME "Lint: OnyxJSON self-test" LABEL lint SCRIPT Scripts/OnyxJSON.py ARGS --self-test)
ox_add_script_test(NAME "Lint: PromoteFixtures self-test" LABEL lint SCRIPT Scripts/PromoteFixtures.py ARGS --self-test)
