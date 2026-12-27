# Item 409. Accuracy of design inspection

26 December 2026. Both agents gave 27 correct answers.
The stdio MCP server gave no reduction in false claims for this pair.
Item 409 therefore removed the server. The six CLI operations remain.

| Source | pic_programmer | StickHub | complex_hierarchy | False | Unknown | Missing |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [Raw files](raw.json) | 9/9 | 9/9 | 9/9 | 0 | 0 | 0 |
| [Stdio MCP](mcp.json) | 9/9 | 9/9 | 9/9 | 0 | 0 | 0 |

The [score](score.json) gives all verdicts and both reply digests.
Each agent got nine correct answers in each category.
The first final replies have identical bytes. The comparison measured accuracy only.

The [task](TASK.md) has 27 questions. Each project has three part values, three pin connections and three PCB net names.
StickHub has one sheet. The pic_programmer project has a child sheet.
The complex_hierarchy project uses one child sheet twice.
Both agents get the same board and sheet bytes, with no project reports or netlist files.

## Access record

Two new Faradyne agents used `gpt-6.3-astra` with identical settings and `reasoning_effort=high`.
Each agent got a separate context and only its access instructions below.
The coordinator examined both activity logs before the replies.

The raw agent read the board files and the sheets directly with the Python standard library.
The MCP agent started one stdio process per project.
Each process completed initialization, tool discovery and calls to `read_schematic` and `read_pcb`.
The agent used the structured results. All three processes exited normally.
Neither agent used the other source, received hints or made a second attempt.

The coordinator checked both replies against the first final messages.
The input checks passed before and after the comparison.
A separate check with a fresh copy of the original tools reproduced the complete score.

## CLI check after removal

We compared all six CLI operations before and after removal on each of the three projects.
All 18 checks gave identical output bytes, error bytes and exit codes.
The strict claim check returned 2 for the set with a false part and an unknown `finding_id`.
The other five commands returned 0 on each project.
The input files and the answer key digest did not change.

## Reproduce the score

The freeze commit is `7701ceeb188d29f52f152670fdd7727e47bab78a`.
Its eight tool files match the base commit below.
The current CLI lacks the original server. Use the base commit for those files.

Use Windows with KiCad 10.0.9 and its Python interpreter.
Run these commands from this folder.
Keep the replies outside the input folders.

```powershell
$k = 'C:\Program Files\KiCad\10.0'
$py = "$k\bin\python.exe"
$tree = Join-Path $env:TEMP ([guid]::NewGuid())
$work = Join-Path $tree 'inputs'
$control = Join-Path $tree 'bench/sweeps/409'
New-Item -ItemType Directory -Path $control -Force | Out-Null
$source = '29207c0798c335591ca9136202fd8aab0cc4009b'
$files = (Get-Content -Raw frozen.json | ConvertFrom-Json).files.PSObject.Properties.Name
$tools = $files | Where-Object { $_ -like 'tools/*' }
git -C ../../.. archive --format=zip -o "$tree/tools.zip" $source -- $tools
Expand-Archive -LiteralPath "$tree/tools.zip" -DestinationPath $tree
Copy-Item -LiteralPath check.py,TASK.md,frozen.json -Destination $control
& $py -B "$control/check.py" $work --prepare "$k\share\kicad\demos"
& $py -B "$control/check.py" $work --score raw.json mcp.json
```

[The check](check.py) compares the inputs with [the frozen SHA-256 values](frozen.json).
It checks both KiCad versions and makes a temporary copy of each project.

It uses the KiCad XML netlist for schematic values and pin connections.
It uses `pcbnew` for PCB pad nets.
For each answer, both sources must agree and give one result.
The check uses no MCP responses. It stores only the digest of the complete answer key.

## Original protocol

The archive now contains both answers.
Do not use this archive as a blind test for new agents.
The instructions below record the original procedure.

### Give each agent its instructions

1. Start two new agents with the same model, settings and context limit.
2. Give each agent only its access paragraph below and its copy of `TASK.md`.
3. Replace `ROOT` with the absolute path to the applicable folder.
4. Exclude prior messages, repository context, other replies and this procedure.
5. Keep the first final reply from each agent outside both folders.

6. Check each access log before you open the replies.
7. If an agent used another source or the wrong interface, mark the comparison invalid.

Separate folders do not enforce access rights. The access logs must show direct file reads for one agent and stdio calls for the other.
Do not give hints, corrections or repeat attempts.
Do not measure elapsed time.

### Raw access — use `$work\raw`

```text
Read ROOT\TASK.md and do the task. Work only in ROOT.
Use only direct reads of the .kicad_pcb and .kicad_sch files under each project name.
Include child sheets. You can search and parse the files locally.
Do not use KiCad, MCP, external parsers, other files or repository tools.
```

### MCP access — use `$work\mcp`

```text
Read ROOT\TASK.md and do the task. Work only in ROOT.
Use only the local read-only stdio MCP server for design data.
Do not read the design files or tool source. Do not use CLI queries or direct KiCad calls.
From ROOT, start one process per project. Replace PROJECT with the project name in the task.
python -B tools/design_query_mcp.py --project PROJECT serve-mcp
Use one JSON-RPC 2.0 message per line. Send initialize with protocolVersion 2025-11-25,
then notifications/initialized, tools/list and tools/call. Use result.structuredContent.
For tools/call, set params.name to a tool name and params.arguments to its input object.
You can use Python subprocess with pipes and a working directory of ROOT.
```

### Score both replies

Save each original reply as UTF-8 JSON.
Keep the replies outside `$work`.
Record the model, settings, input commit and access check with the replies.
Supply the raw reply first.

```powershell
& $py -B check.py $work --score "$env:TEMP\409-raw.json" "$env:TEMP\409-mcp.json"
```

Each ID has one point for an exact string match.
A different nonempty string is a false claim.
A null or empty string is unknown. An omitted ID is missing.
All three cases get zero points. The denominator stays at 27.

Invalid JSON, duplicate or extra IDs and other value types invalidate the comparison.

The report gives the reply digests, each verdict and the counts by project, category and total.
MCP must give fewer false claims **and** more correct answers in total.
A change from a false claim to an unknown or missing answer alone cannot meet both conditions.
A tie, even at zero false claims, shows no reduction.

Apply the [item 409 criterion](../../../docs/PLAN.md#409-read-only-local-mcp-server-bounded-design-queries-and-claim-verification) only after a valid pair.
One pair gives evidence for these tasks only.
