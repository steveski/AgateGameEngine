# Formatting lints (docs/Design/Testing.md §9.1, §18; docs/Requirements.md B11, M10). "Lint: format" checks that every
# Onyx-owned C and C++ source, Vendor/Integration/ included, is what the pinned clang-format makes of it with the
# repository's .clang-format; "Lint: Format self-test" proves Format.py's selection, checks and tool pin in temporary
# repositories, and that .clang-format reproduces the CodeStyle §2 example and the §3 include groups (T11).
ox_add_script_test(NAME "Lint: format" LABEL lint SCRIPT Scripts/Format.py ARGS --check)
ox_add_script_test(NAME "Lint: Format self-test" LABEL lint SCRIPT Scripts/Format.py ARGS --self-test)
