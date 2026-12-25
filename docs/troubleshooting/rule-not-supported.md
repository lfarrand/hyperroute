# Rule not supported

## Evidence

Keep the exact message, rule name, selector, affected objects and layer.
Record the job and its options. Keep the project, custom rules and fabrication profile together.
For a missing input, record the value and source that the check requires.

## Probable causes

The job can read only part of a rule. A selector can match no objects.
A profile can specify a different layer count. An audit can lack the data for a decision.

## Safe next step

Check the rule in KiCad and supply the missing data from an approved source.
Use --stop-on-ignored-rule to stop a job that cannot apply a custom rule in full.
Keep the original limit. If the check still cannot run, get an independent check before you accept the result.
