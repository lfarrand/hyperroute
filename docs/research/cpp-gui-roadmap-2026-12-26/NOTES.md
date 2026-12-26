# Native C++ design workspace. Research of 26 December 2026

## Scope and evidence

I checked [the plan](../../PLAN.md) at `origin/main` (`6d53097a`).
I also read items 1 to 414 at `origin/merge-train-17` (`a1768f3a`).
I used the train to identify work that the base branch does not yet contain.
The plan keeps the original status of each item on the base branch.

Parallel CLI completed three deep research requests with the `pro-fast` processor.
Each link identifies the request and its report.

- [Part data, stock, terms and model endpoints](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028bd88917a63beedb3)
- [Four design tools and the graphics threads](https://platform.parallel.ai/play/deep-research/trun_a9856c03704240289f29f8dc54888619)
- [Schematic navigation, edits and synchronization](https://platform.parallel.ai/play/deep-research/trun_a9856c03704240289507d0477304374a)

I checked key claims with Parallel CLI extracts from the primary sources below.
I used public documentation. I did not send a board or use a supplier account.
The research does not prove production access, stock accuracy or interface speed.

## Request map

The middle column identifies work to reuse. The last column gives the new work in phase BE.

| Request | Prior scope | Native desktop work |
| --- | --- | --- |
| 1. Part search | 43, 157 and 176 supply part data. Item 286 protects offline use. | 430 isolates credentials. Items 431 to 434 cover stock, evidence, alternatives, status and optional AI. |
| 2. Local search | 109 supplies board facts. Item 409 covers queries from tools. | 418 searches all board categories as the user types. |
| 3. Separate 3D thread | 85, 378 and 413 cover browser views. | 417 builds and draws the scene offscreen. |
| 4. Blocks | 47, 302, 347 and 348 cover inference, forces, export and areas. Item 388 supplies templates. | 428 estimates the shape and area. The user can place a block and try a route. |
| 5. Linked selection | 198 and 400 supply circuit identities. Item 413 links the parts list to board views. | 421 links sheets, pins and nets to copper with color and dim controls. |
| 6. Copper polygons | 68 and 326 cover pours and holes. | 424 adds the 45-degree snap and the Shift override. |
| 7. Manual traces | 119 and 122 check locations and manual routes. Item 278 supplies guides. | 423 enforces the net and shows clearance at the cursor. |
| 8. Zone fills | 325, 365, 396 and 414 cover fill checks, refill and comparison. | 425 previews and applies the verified result. |
| 9. Ruler | 247 and 251 cover insulation geometry. | 427 measures points, edges, offsets, clearance and creepage in both views. |
| 10. Local rules | 67, 348, 351 and 374 read or check areas and rules. | 426 creates a box or polygon and shows the effective limits. |
| 11. Electrical classes | 44, 49, 69, 100, 341, 366 and 367 supply load and signal checks. | 429 sets pin and trace values. Items 432 and 434 supply evidence and optional proposals. |
| 12. Layer panel | 85 supplies browser controls. | 416 adds the active layer, visibility switches and wheel control. |
| 13. Workspace | The desktop already has an option panel and a command runner. | 415 to 417 add the document, split views and common inspector. |
| 14. Product comparison | 129, 277, 321 and 409 to 414 cover parts of these tasks. | 435 to 438 add one distinct workflow per product. |
| Additional request. Native schematic viewer and editor | Item 400 supplies the file operations. | 419 to 422 add the vector view, edits, ERC markers, linked selection and two-way synchronization. |

### Code and status checks

- `src/gui_app.cpp` searches command options. `src/gui_main.cpp` owns the native frame loop. `src/gui_runner.cpp` starts the command process.
- `src/live_view.cpp`, `src/live_view_3d.cpp` and `src/live_scene.cpp` serve the browser. The train marks item 413 complete.
- The train marks items 348, 400 and 401 complete. The base plan still lists them as open. Item 401 generates footprints. It does not certify substitute parts.
- Items 302, 411, 412 and 414 remain open on the train. Items 286 and 409 remain in progress. Item 410 covers interface changes between revisions.
- `include/kr/region_infer.hpp` declares `discover_functional_regions`. Item 347 exports the groups. Item 388 already checks the pin map and local copper. A diagram without dimensions gives no distance.
- `include/kr/routing_plan.hpp` supplies the refill option. `include/kr/zone_fill_check.hpp` states the limits of saved fill checks. The new view must use KiCad for a final refill.
- Item 129 kept an optional repair move. Its trial did not recover a connection. Item 436 covers a user drag with fixed endpoints. It makes no claim about automatic repair.

## Sources for the four design tools

I selected features that remove a manual step between a design change and its check.
These choices express a design priority. They do not measure product popularity.

| Product and primary source | Documented action | Decision |
| --- | --- | --- |
| Altium Designer. [Find Similar Objects](https://www.altium.com/documentation/altium-designer/find-similar-objects-tools?version=22) and [multiple objects](https://www.altium.com/documentation/altium-designer/editing-multiple-design-objects?version=16.1) | A sample object supplies the filter properties. The user can change shared values. | Item 435 adds a batch preview and one undo. |
| KiCad 10. [PCB Editor](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html) | Walk Around keeps obstacles fixed. Shove can move permitted copper during a drag. | Item 436 checks the entire move. Item 423 always refuses an illegal connection. |
| Backplane. [BackplaneWorks](https://github.com/BackplaneWorks/Backplane) and [design review](https://github.com/BackplaneWorks/Backplane/blob/main/docs/design-review.md) | Backplane runs local file checks after a save. It can send markers to its KiCad editors. | Item 437 adds revision checks to desktop markers. Reuse the item 411 fabrication view. |
| BoardRepo. [Review and history](https://boardrepo.com/news/pcb-design-review-from-a-link) | Restore creates a new revision. History retains the change that the user reversed. | Item 438 applies this rule to local project snapshots. |

[Altium net controls](https://www.altium.com/documentation/altium-designer/pcb-connection?version=21) include net colors and a dim mode.
[Rooms](https://www.altium.com/documentation/altium-designer/pcb/rooms) limit the scope of rules.
[Distance tools](https://www.altium.com/documentation/altium-designer/pcb/measuring-distances) distinguish object gaps from point distances.
Items 421, 426 and 427 include these features.
The Shift override in item 424 comes from the request.

The [BoardRepo audit](../boardrepo-2026-12-25/NOTES.md) separates the product video from the public interface.
The video does not prove access to live inventory.
Phase BD already covers browser comparison, review anchors and fabrication checks.
Phase BE adds no hosted repository, chat service or automatic upload.

## Native schematic view and editor

The [KiCad schematic manual](https://docs.kicad.org/10.0/en/eeschema/eeschema.html) describes shared sheets, bus labels, the net navigator and ERC markers.
The [file format](https://dev-docs.kicad.org/en/file-formats/sexpr-schematic) uses an instance path.
Two instances can share one source file.
A wire intersection alone does not join the wires.
A bus entry alone does not assign a signal.

The [Altium comparison panel](https://www.altium.com/documentation/altium-designer/sch-pcb/keeping-synchronized?version=24) links differences to design objects.
The direction of an update matters.
The user must see the selected direction and each affected instance before a write.

On the train, `include/kr/schematic_writer.hpp` defines `SchematicEditSpec` and `BoardSyncReport`.
Item 400 supplies `apply_schematic_edits`, `extract_schematic_netlist_memory`, `sync_schematic_to_pcb` and `sync_pcb_to_schematic`.
The sheet Y axis points down. The local symbol Y axis points up.
Use one transform for vector output and hit tests.
Use the sheet path and unit for selection.

Stage changes on a copy. Compare the netlist before and after the edit.
Run `kicad-cli sch erc` on that revision.
A click on a marker must select its sheet instance.
A click on a pin must never start a file update.

## Graphics and edit safety

The [Dear ImGui maintainer](https://github.com/ocornut/imgui/issues/2932) warns against concurrent calls on one context.
[Direct3D 11](https://learn.microsoft.com/en-us/windows/win32/direct3d11/overviews-direct3d-11-render-multi-thread-intro) requires exclusive context access.
Microsoft recommends the same thread for the immediate context and `Present`.
[GLFW](https://www.glfw.org/docs/latest/context_guide.html) permits only one current thread per OpenGL context.

Keep the desktop context and window events on the main thread.
Use a separate Direct3D device and context for the worker or a shared OpenGL context with exclusive thread ownership.
Use a completed image transfer if the backend cannot share textures safely.
A deferred command list alone does not execute the draw on the worker.

Publish the image, object IDs and camera revision together.
Check GPU completion before display and before reuse of a texture.
Discard old frames without a wait in the input loop.
Keep the CPU checks independent of the screen image.
Check exact coordinates, net identity, clearance and connectivity before a copper change.

## Component sources

Use structured fields for the first search.
Use manufacturer documents for limits, pin functions and reference circuits.
Use a fresh distributor response for stock.
Each source answers a different question.

| Source | Evidence and limits | Use in items 431 to 433 |
| --- | --- | --- |
| Nexar and Octopart. [GraphQL examples](https://support.nexar.com/support/solutions/articles/101000494582), [stock](https://support.nexar.com/support/solutions/articles/101000434627-supply-differences-in-inventory-level-between-api-octopart-com), [lifecycle](https://support.nexar.com/support/solutions/articles/101000434626-supply-lifecycle-information-for-parts) | One query can return offers from several sellers. Regular feeds can be old. Country affects the result. Some fields require [extra access](https://support.nexar.com/support/solutions/articles/101000542739-plan-add-on-specific-data-fields). | Use an exact part match for discovery. Select the destination. Request live data explicitly where available. Keep the manufacturer status separate. |
| DigiKey. [Product Information V4](https://developer.digikey.com/products/product-information-v4/productsearch) and [freshness](https://developer.digikey.com/faq/products-plans-and-apis) | Keyword results can be 24 hours old. ProductDetails gives current availability. The API also supplies substitutes. | Use the registered OAuth application. Refresh the selected order code with ProductDetails. Separate factory stock from available units. |
| Mouser. [Search API](https://www.mouser.com/en/api-search) and [V2 fields](https://api.mouser.com/api/docs/V2) | The API key gives access to attributes, availability, lifecycle and replacement fields. The published limits are 30 requests per minute and 1,000 per day. | Request a specific part on demand. Keep a replacement separate from another pack size. Treat ambiguous quantity text as unknown. |
| Farnell. [Query parameters](https://partner.element14.com/search_api/Query_Parameters), [inventory](https://partner.element14.com/search_api/Inventory_Example) and [attributes](https://partner.element14.com/search_api/Large_Example) | The store ID selects the market. The response can separate warehouse quantities and expected receipts. | Use a partner key and the correct store. Do not count receipts as stock. An alternative flag gives no proof of compatibility. |
| RS Online. [Lookup](https://api-portal.nonprod.rs-online.com/product/12583) and [Product Stock](https://api-portal.nonprod.rs-online.com/product/11571/api/11341) | The sandbox describes country, quantity, back orders and the earliest date. It requires a client ID and secret. I found no proof of public production access. | Require production approval for direct access. Otherwise use a permitted RS offer from Nexar or show unavailable. |

Direct APIs require separate accounts, quotas and field maps.
They can give a more specific answer for one seller.
One Nexar query can reduce that work.
It does not guarantee coverage of all four sellers.
Do not add an aggregate offer to the same direct offer.

The [Nexar terms](https://nexar.com/api/legal) limit storage to 24 hours and restrict competitive use.
The [Mouser terms](https://www.mouser.com/en/apiterms) and [Farnell terms](https://partner.element14.com/terms) prohibit storage of API content.
Check the agreement for each account before use.
Disable any use that lacks permission.
Do not copy restricted data to the offline cache, project history or model request.

### Attribute checks and status

The [TI DS90LV011AQ datasheet](https://www.ti.com/lit/gpn/ds90lv011aq-q1) gives typical values at 3.3 V and 25 °C.
Its maximum frequency has separate input and output conditions.
The [TI reference design](https://www.ti.com/tool/TIDA-010008) supplies a schematic and board plots.
A reference circuit does not establish a safe current for another board.

Reuse `LocalDatasheets` and `resolve_layouts` in `tools/part_data_fetch.py`.
Keep the value qualification from `include/kr/part_data.hpp`.
Compare the order suffix, pin map and package before an attribute transfer.
Show the source table beside a proposed value.
Reject a guess if the PDF loses a column or unit.

The proposed status rule uses a positive order quantity and a nonempty set of required sellers.
The user selects both values.
This conservative rule avoids a green result from one seller when another has no data.

| Priority | Condition | Circle and text |
| --- | --- | --- |
| 1 | The manufacturer marks the part obsolete or NRND. | Red. Show the exact status. |
| 2 | The lifecycle is unknown or sources disagree without a confirmed manufacturer status. | Gray. Check the lifecycle. |
| 3 | The part is active. A fresh quantity at a required seller is below the order quantity. | Amber. Show the shortage. |
| 4 | The part is active. Each required seller has enough fresh stock. | Green. Show the quantity and time. |
| 5 | Other data are missing or stale. | Gray. Show the reason. |

## Optional AI and the offline boundary

Item 286 covers the engine and plugin.
The desktop starts with no service enabled.
The local search and manual class controls need no model.
Only a separate helper can send approved data.
The helper must not start on file open, key entry or a local search.

- [OpenAI Structured Outputs](https://platform.openai.com/docs/guides/structured-outputs) uses `text.format` with Responses. A refusal or incomplete reply requires separate treatment.
- [Anthropic Structured Outputs](https://platform.claude.com/docs/en/build-with-claude/structured-outputs) uses `output_config.format`. Check the stop reason before use.
- [Ollama compatibility](https://docs.ollama.com/api/openai) covers a subset of endpoint features. A local server still needs explicit consent.

Select a protocol profile with its URL, model, authentication method and schema.
Use a separate key for each approved origin.
Store only a credential reference in preferences.
Use the [Windows credential store](https://learn.microsoft.com/en-us/windows/apps/develop/security/credential-locker), [Apple Keychain](https://developer.apple.com/documentation/security/adding-a-password-to-the-keychain) or [Secret Service](https://specifications.freedesktop.org/secret-service/latest-single).
If the store is unavailable, refuse persistent storage.

For part search, request typed filters with units and bounds.
For a pin, request a proposed class with an evidence reference.
Verify the pin, connected net and source conditions locally.
A model cannot supply stock, change copper or relax a rule.
Reject unexpected fields and instructions from source documents.
Retain only values that the user accepts and has permission to keep.

## Six desktop patterns from the Backplane review

Lee supplied descriptions from seven experimental views.
These notes describe possible controls for HyperRoute.
They do not establish which features a public release supports.

| Item | Prior scope | Additional desktop behavior |
| --- | --- | --- |
| 439 | Items 416 and 421 control layers and net colors. Item 412 supplies anchors. | Filter selectable objects independently of visible layers. Isolate a group and attach numbered notes to precise targets. |
| 440 | `Ctrl+K` selects the option search in `src/gui_app.cpp`. Items 263, 271 and 414 supply fabrication limits. | Extend that shortcut to all commands. Keep the BOM, lifecycle, checks, terminal and fabrication comparison in one drawer. Preview reversible rule changes. |
| 441 | Item 85 shows progress. Item 269 reports density by layer and cell. Item 409 supplies local queries. | Mark active regions on the canvas. Link a question about the selection to verified values and both views. Keep the assistant off by default. |
| 442 | Items 378 and 417 supply the scene and interactive view. | Give the offline path tracer a separate job. Show sample progress. Keep the camera controls live during export. Make OIDN optional. |
| 443 | Items 400 to 402 supply symbol, footprint and package data. | Edit library parts in separate tabs. Inspect the enclosure assembly and locate clearance, wall and overhang faults in the mechanical view. |
| 444 | `include/kr/gui_theme.hpp` defines two themes and a contrast check. | Separate interface presets from board colors. Let the user change text, shape and density. Check contrast before release. |

A display filter must never change a design rule or exclude a body from a clearance check.
A fabrication profile can tighten a rule. A price difference alone cannot authorize a weaker rule.
The assistant uses the same consent controls as item 430. The engine and plugin stay offline under item 286.
