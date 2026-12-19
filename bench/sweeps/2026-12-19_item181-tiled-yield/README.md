# Item 181. Sequential stop rule on synthetic tiled video

The comparison is open. The router defaults stay the same. These synthetic boards
cannot show how the rule affects a real PCB.

Use the same binary, DSN, project rules and 32 requested threads for each pair.
Set `--no-wide-batch --max-iterations 40 --stall-iterations 6 --profile-budget`.
Change only `--yield-stop-exp`, from `40000000` to `0`. Zero disables the yield
test. It does not disable the stall test. Use ordinary pages and no time limit.

The router normally sizes the shared second chance and repair budget from work
already done. An early stop can reduce that budget. For this experiment only,
apply [fixed-pool.patch](fixed-pool.patch) to a separate source archive before
you build. It passes the existing floor of 65,000,000 expansions to the test
hook in `GridRouter::run`. Verify the reported pool limit in both runs.
This limit applies to the shared pool. It does not cap all work on the board.
Never use this build for a release or a default benchmark.

At pass 10, compare the best conflict count through pass 6 with the best
through pass 10. Count the fine expansions in passes 7 to 10. Subtract
`coarse_expansions` from each phase total before you use `tools/tail_pricing.py`.
The rule stops only if the sum exceeds 40,000,000 times the larger of one and
the decrease in the best count. The stall test takes precedence.
