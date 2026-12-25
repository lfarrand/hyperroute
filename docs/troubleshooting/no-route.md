# No route

## Evidence

Save the command, the input file names, the first error and the report.
Check that the input files are readable and the output directory is writable.
If routing started, use --explain-unrouted. Record the search result and the names of the nets in the way.

## Probable causes

A read or write error can prevent a session. A fixed obstacle can close a path.
A wide net can block the path even when the count of conflicting vertices is zero.
A cancelled search gives no proof that the path is closed.

## Safe next step

Correct the first file error before you change the board. For a blocked path, inspect both ends on a copy.
Check the placement and the clearance of each blocking net. Keep locked copper in place.
Repeat the route. Check the open connections and run KiCad DRC.
