# The layering lint (docs/Design/Testing.md §9.4, §18; docs/Architecture.md §4): Scripts/CheckLayering.py over every
# Onyx C and C++ file of the tree, and its self-test, which seeds every rule's violations and allowed forms against the
# committed Scripts/LayeringRules.json in temporary trees under TestOutput/Tmp.
ox_add_script_test(NAME "Lint: layering" LABEL lint SCRIPT Scripts/CheckLayering.py)
ox_add_script_test(NAME "Lint: CheckLayering self-test" LABEL lint SCRIPT Scripts/CheckLayering.py ARGS --self-test)
