# "Lint: AgentDocs" (docs/Architecture.md §17.1, D48, D112; docs/Design/Testing.md §9.5a, §18): the structure mode of
# Scripts/CheckAgentDocs.py over AGENTS.md, CLAUDE.md, every skill and the project template's agent files, with the
# rules of Scripts/AgentDocsRules.json; and its self-test, which seeds every violation in temporary repositories.
ox_add_script_test(NAME "Lint: AgentDocs" LABEL lint SCRIPT Scripts/CheckAgentDocs.py)
ox_add_script_test(NAME "Lint: CheckAgentDocs self-test" LABEL lint SCRIPT Scripts/CheckAgentDocs.py ARGS --self-test)
