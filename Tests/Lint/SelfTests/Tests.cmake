# The self-tests of WP 2.0's scripts (docs/Design/Testing.md §18: a "Lint: <Script> self-test" for every script):
# Scripts/Vendor.py, offline against its local fixtures (docs/Dependencies.md §7.2), and Scripts/OnyxJSON.py, the
# canonical writer and strict reader of every script (Testing.md §10.2).
ox_add_script_test(NAME "Lint: Vendor self-test" LABEL lint SCRIPT Scripts/Vendor.py ARGS --self-test)
ox_add_script_test(NAME "Lint: OnyxJSON self-test" LABEL lint SCRIPT Scripts/OnyxJSON.py ARGS --self-test)
