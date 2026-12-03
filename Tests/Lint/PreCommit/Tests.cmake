# Commit-gate lints (docs/Design/Testing.md §10.3, §18, T18; Arch §17.3-§17.5, D47, D74, D76, D113; docs/Requirements.md
# B3, B9, B12, M10). "Lint: PreCommit self-test" proves every commit-hook rejection with the real hooks and scripts in
# temporary repositories (stand-ins for the check scripts and cmake): the pre-commit wiring, the subject, the author
# trailers and the four Work-Package forms, the GateRecord and ReviewRecord requirements, reviews of untracked files and
# across rebases, the generated trailers, the audit of the bootstrap and of every later commit in the original
# repository and in three kinds of clone, the pre-push hook and NewWorkPackage.py create --target-cmake. "Lint:
# NewWorkPackage self-test" proves create, check's path rules (owned globs, frozen headers, target CMakeLists.txt files,
# forced updates), list and remove; "Lint: OnyxGit self-test" proves the shared git module: temporary-index tree hashes,
# patch-ids that no git configuration changes, trailers, Work-Package values and the self-tests' git environment, in
# which no git process starts automatic maintenance.
ox_add_script_test(NAME "Lint: PreCommit self-test" LABEL lint SCRIPT Scripts/PreCommit.py ARGS --self-test)
ox_add_script_test(NAME "Lint: NewWorkPackage self-test" LABEL lint SCRIPT Scripts/NewWorkPackage.py ARGS --self-test)
ox_add_script_test(NAME "Lint: OnyxGit self-test" LABEL lint SCRIPT Scripts/OnyxGit.py ARGS --self-test)
