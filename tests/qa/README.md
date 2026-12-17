# Reproducing the Ubuntu QA run

See the [results for checks 1–13](testing-qa.md). The [main script](qa.py) runs all checks. Use the [separate recovery script](exact/retest.py) for the final timing of check 13.

Run the commands from the repository root in a full clone containing the tested commit. The temporary checkout pins the tested draft-main revision even when the scripts are on testing-qa.

Use an isolated Ubuntu 24.04 environment with Python 3, Git, build-essential, tar, iproute2, procps and netcat-openbsd. The scripts expect a checkout at `$HOME/T04-jobrunner` and verify its HEAD. These commands use a temporary HOME and separate output directories to keep the current checkout and previous results intact.

Check that TCP port 5000 is free and that no unrelated processes match the sleep commands in the scripts. The server may listen on all interfaces. Use a private test environment.

```bash
set -e
repo=$(git rev-parse --show-toplevel)
bundle="$repo/tests/qa"
git cat-file -e 6715394dd2dc2baf899fd6a844153734e3ac5466^{commit}
work=$(mktemp -d)
git clone --local "$repo" "$work/T04-jobrunner"
git -C "$work/T04-jobrunner" checkout --detach 6715394dd2dc2baf899fd6a844153734e3ac5466
mkdir "$work/main" "$work/exact"
echo "$work"
(cd "$work/main" && HOME="$work" python3 "$bundle/qa.py" >trace 2>&1)
(cd "$work/exact" && HOME="$work" python3 "$bundle/exact/retest.py" >trace 2>&1)
```

Compare the generated logs with the expected results in the report. A zero script exit code alone does not establish that every check passed. The commands produce new local evidence. Keep all output outside Git.

The printed directory contains separate main and exact runs. Review the numbered logs, trace and server output. For check 13, use the exact run and compare the dispatch of B before and after restart. Original run evidence is available on request.
