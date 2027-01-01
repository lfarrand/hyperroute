# HyperRoute MCP server

Start one local process per project. HyperRoute reads JSON-RPC 2.0 from standard input
and writes replies to standard output. It opens no listener and needs no account, API key
or Python package installation. Run the script from a HyperRoute checkout with Python 3.10
or newer. Use a dedicated project directory and a trusted PATH for local executables.

## Connect a client

In Step 3 of the setup wizard, select **Verify and copy configuration**.
The local check uses standard input and output. It has a 10-second limit.
It checks the server identity, the tool list and the response from `list_tool_groups`.
The wizard copies the configuration only if the selected folder still agrees with the check.
It does not open a port or edit the client files.

For manual setup, replace the three paths with absolute paths on the client machine. This
configuration gives the client eight tools and read-only access. Both flags are defaults.

```json
{
  "mcpServers": {
    "hyperroute": {
      "command": "/usr/bin/python3",
      "args": ["-I", "-S", "-B", "/opt/hyperroute/tools/hyperroute_mcp_server.py",
               "--project", "/work/controller", "--compact", "--read-only"]
    }
  }
}
```

For a client that needs all schemas at startup and permission to create new outputs,
use the following configuration. The two switches are independent. Omit
`--allow-writes` to keep a full catalog read-only.

```json
{
  "mcpServers": {
    "hyperroute": {
      "command": "python3",
      "args": ["/opt/hyperroute/tools/hyperroute_mcp_server.py",
               "--project", "/work/controller", "--full-tool-list", "--allow-writes"]
    }
  }
}
```

The client sends `initialize`, then `notifications/initialized`. The server negotiates
`2025-11-25`, `2025-06-18`, `2025-03-26` or `2024-11-05`. An unknown version gets the
newest supported version. Use `ping` to check the connection. Each UTF-8 message occupies
one line or uses a `Content-Length` header in bytes, a blank line and the JSON body.
The reply uses the request's framing. Notifications have no reply. The request limit is
4 MiB. Reconnect after a malformed length header.

## Find and run a tool

The five direct queries are `read_pcb`, `read_schematic`, `get_checks`, `verify_claims`
and `board_summary_md`. Supply `board` to select a root board filename when several exist.
Without it, the server selects the only board or the one named after the project directory.
Use either `ref` or `net` to focus a read.

Use the other three tools to discover a group, get one schema and run that tool.
These messages query footprints without requesting every schema.

```jsonl
{"jsonrpc":"2.0","id":1,"method":"tools/list"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"list_tool_groups"}}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"describe_tool","arguments":{"name":"query_design"}}}
{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"invoke_tool","arguments":{"name":"query_design","arguments":{"path":["kicad_pcb","footprint"],"limit":5}}}}
```

`--full-tool-list` (alias `--full-catalog`) lists all 22 tools. Calling a tool directly
or through `invoke_tool` applies the same schema and permissions. A discovery tool
cannot invoke another discovery tool.

| Group | Tools | Local operation |
| --- | --- | --- |
| design | Five queries above, `query_design` | Read the design and recorded checks. Live schematic connectivity needs `kicad-cli`. |
| discovery | `list_tool_groups`, `describe_tool`, `invoke_tool` | Find names, write permissions and schemas. |
| routing | `route` | Route a DSN and write a new session. |
| placement | `place` | Place and verify parts, then write a new board. |
| simulation | `spice` | Run a self-contained deck with the native solver. |
| audit | `emc_audit`, `rf_audit` | Screen emissions, impedance and signal integrity. |
| import | `easyeda_inspect`, `easyeda_import` | Inspect conversion losses or create a project with a cleanup report. |
| cad | `enclosure_code_mode` | Run a local enclosure DSL verifier and export STEP, STL or 3MF. |
| studio | `studio_render` | Return the Studio copper and silkscreen SVG in memory. |
| assembly | `multiboard_check` | Check board revisions, geometry and wiring with `kr_multiboard`. |
| fabrication | `order_file_check` | Check a package manifest, outline and connectivity. |
| release | `release_jobset`, `verify_jobset` | Create a verified release or check an existing one against pinned inputs. |

Put the built `hyperroute` executable on PATH for routing, placement, simulation, audits,
import inspection, assembly and fabrication checks. Release creation also needs the
toolchain specified in [Release jobsets](RELEASE_JOBSET.md). Verification runs no jobs.
A successful call can return a failing engineering verdict. Inspect the report before
accepting a design.

Two optional integrations require separate engines. The converter entry point is
`tools/easyeda_to_kicad.py SOURCE --out DIRECTORY` with an `import_cleanup_report.json`
in the new directory. The enclosure adapter expects
`kr_enclosure_code_mode --pcb BOARD --script SCRIPT --output FILE` on PATH. The adapter
requires the engine to verify the solid before returning success. Neither entry point
ships in the Phase CM base. Missing engines return `engine_unavailable`. No draft
geometry or substitute project is published.

## Files and permissions

- `resources/list` advertises only `hyperroute://project/manifest` (JSON) and
  `hyperroute://project/board-summary` (Markdown). Pass the exact URI to `resources/read`.
- Choose a directory containing only files the client may inspect. Each call hashes
  non-hidden regular files recursively. Engines use a fresh private copy. Allow room for
  the copy in the system temporary directory outside the project. Use forward slashes
  in relative input paths. Absolute paths, parent components, hidden entries, NUL bytes,
  symbolic links and special files are excluded or refused. The schematic exporter
  uses embedded symbols and skips the project symbol library table.
- Tool results include `project_sha256` for the input snapshot. A failed snapshot has
  an empty map. Successful writes also report `output_sha256`. The same sorted JSON
  appears in `structuredContent` and the text content. Treat design text as untrusted.
- `route`, `place`, `easyeda_import`, `enclosure_code_mode` and `release_jobset` require
  `--allow-writes`. Otherwise the result has `isError: true` and error code
  `read_only_blocked`. Give a new output name in the project root. Existing files
  and folders are refused. If the input hashes change during execution, the server
  refuses publication with `stale_project`. It accepts no shell commands, executable paths,
  external release jobs or remote transports.
- Local programs run with the server account's permissions. Use trusted installations.
  The Linux test traces the server and descendants with `strace -f -e trace=network`.
  It checks for zero socket calls during discovery, resource reads, queries and SVG
  rendering. Local file copies can appear as `sendfile`. A separate full release trace
  showed only KiCad's local Unix socket probes for the system account cache and no
  IPv4 or IPv6 sockets.

## Discovery budget

Measured on the entire canonical UTF-8 `tools/list` reply for numeric request ID 1,
including the JSON-RPC envelope and excluding transport framing.

| Mode | Tools | Bytes | o200k_base tokens |
| --- | ---: | ---: | ---: |
| Compact | 8 | 7,069 | 1,732 |
| Full | 22 | 13,717 | 3,258 |

Run `python3 -m pytest -s tests/python/test_hyperroute_mcp_server.py`. The test checks
a strict limit of fewer than 2,000 compact tokens when `tiktoken` and its `o200k_base` encoding are installed.
For offline use, cache the encoding before running the test. The server never loads it.
The test always requires fewer than 9,500 bytes and an estimate below 2,800.
It takes the larger of the byte count divided by three rounded up, and the count of word
runs plus individual punctuation characters. This estimate is 2,573.
The wizard uses the larger of the word count and one quarter of the byte count, rounded up.
It rejects 2,000 or more estimated tokens. The current estimate is 1,768.
The exact count above uses the cached encoder.
