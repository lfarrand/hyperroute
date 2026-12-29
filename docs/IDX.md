# Offline review of mechanical changes

Item 613 supports a file exchange between two users of the same profile.
The API is in [idx_exchange.hpp](../include/kr/idx_exchange.hpp).
The library does not open a network connection or read a path from a message.

## Procedure

1. Supply the board bytes, project, rules and sequence in `IdxRevision`.
2. Add the local regions and enclosure limits if applicable.
3. Call `idx_baseline` with a unique transaction ID. Keep this common revision on both sides.
4. Export the record with `idx_xml` or `idx_json`.
5. On the other side, read the record with `read_idx_xml` or `read_idx_json`.
6. Copy the items. Change the dimensions or positions. Keep each UUID and source digest.
7. Call `idx_propose` with the common baseline, a new transaction ID and the items.
8. Return the proposal to the board owner.
9. Call `idx_review` with the common baseline, current revision and proposal.
10. Compare the three values for each ID. Select `Accept` or `Reject` for each change.
11. Call `idx_stage` with these decisions. Keep the complete output revision, its sequence and its local regions.
12. Return the response to the other user. Use `idx_apply_response` on the original common revision.
13. Exchange a new baseline to include independent electrical edits.

The caller controls the save operation. An exception cancels the entire operation.
A rejection keeps the current object. Omission of an item from a proposal does not delete it.

The response includes the SHA-256 digest of the proposal. The digest binds the decisions to the exact proposal.
A digest does not identify the sender. Keep the trusted baseline separate from the proposal.

## Records

The [public ProSTEP guidelines and schema](https://ecad-mcad.org/) define the EDMD transaction elements.
This profile uses the 3.0 and 4.0 namespaces. It has no third-party certification.
A baseline uses `EDMDDataSet`, `SendInformation` and `BaseLine`.

Each change uses `SendChanges`, `NewItem` and `PredecessorItem`.
The item identifier contains the system scope, UUID and sequence.
The response uses `Accept` with a Boolean value. False means reject.

The header and item `Description` elements contain the local `idx-1` JSON fields.
The reader requires this profile with its prefixes, field order and fixed epoch for the unused creation time.
It permits white space between elements. It rejects entities, document type declarations and extra data.
It does not interpret arbitrary EDMD shape graphs.

The limit is 16 MiB per document, 10000 items and 100000 points.
Each item can contain up to 4096 points.
IDs use ASCII letters, digits, dots, underscores, hyphens and colons.

The board origin is fixed. X increases to the right. Y increases down.
Lengths are integer nanometers. Angles are integer millidegrees in the board frame.

The local JSON record has a header and an array of items in ID order.
The header contains the board digest, frame, type, version, sequence and transaction ID.
In a baseline, `base_sha256` covers the project, rules and enclosure.
In a proposal or response, it covers the complete baseline.
The source digest covers the original board object with its pads and nets.

## Limits and checks

The profile changes objects in the baseline. It preserves the side, drill diameter, locks and vertex count.
It supports lines, arcs, circles, rectangles and straight polygons on Edge.Cuts.
It supports a single polygon per native keepout and a centered hole with one pad.
Components use the numeric `Height` property in millimeters.

The local revision holds rectangular keepins, height limits and bend regions.
These regions apply to both sides. Each keepin must contain all component envelopes.
A bend region excludes components. The profile does not simulate a fold.

The optional rectangular enclosure limits the board and component envelopes in X and Y.
It limits component height separately on each side. An unknown height or envelope prevents approval when the check needs it.

Review checks each move separately. The final check uses all accepted edits together.
The library checks the outline, courtyards, keepouts, locked groups and envelope limits.

KiCad 10.0.9 checks private copies of the current board and the result.
The library refills copper zones before the final check.
A new violation or open connection cancels the change.
Set `KR_TEST_IDX=1` to include the live KiCad cases in the Catch2 group `[idx]`.
