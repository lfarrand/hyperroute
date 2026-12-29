# BackplaneWorks Public Repository and EDA Review

**Review date: 29 December 2026.** All times below use UTC. The latest observed Backplane branch commit has a committer time of **08:09:39** on that date. This is a dated public snapshot. It is not an end-of-day archive. [2]

## Executive Summary

- **Repository scope**: The organization lists **seven public repositories**. This includes `.github` and the new experimental `kicad-blood` repository. The API continuation is empty. The six supplied repositories do not form the complete organization inventory. [1]
- **Branch changes**: Backplane is **316 commits ahead** of its review commit. KiCad Blood is **one commit ahead**. The other four supplied comparisons are identical. Do not infer a new release from these branch changes. [41][42][20][21][22][23]
- **Release identity**: Backplane **v0.17.3** points to `92bb84ca5cf2cba6e54f74b407d836082d895680`. The named nightly points to `84f0dddd8638cbc6a8fcdb2b2b130896f20447b7`. Neither is the supplied review commit or the current branch tip. [26][27]
- **New interoperability work**: PR **#3264** merged on **28 December at 11:39:21**. It adds a reported, confirmed KiCad 10 project export and built-in GerbView access. Its Linux export test preserved all **57 nets** in one three-sheet project. Mac and Windows application tests remained open. [30][30][30][30]
- **New safety corrections**: PR **#3295** merged on **29 December at 06:08:19**, as commit `667302a28fda8a449bad22833b1beb6f08a4d413`. It addresses a net-tie bypass, non-plated drill cuts, and pooled BOM demand. The older rendered PR page still says “open”; the API and main history show the merge. [43][43][44]
- **Experimental engine risk**: Blood **18.2** fixes missing sub-sheet components that could cause Update PCB to offer deletion. It still permits some incomplete command-line exports to exit successfully with warnings. Keep regular KiCad available. [19][19][19]
- **Benchmark limits**: Blood matches **374/374 readable QA DRC reports**, but this is agreement with capped reference reports. Extra findings above the caps remain unverified. It is not proof of complete DRC equivalence. [33][33][33]
- **Reuse risk**: The top-level MIT label does not cover every delivered component. KiCad and Blood use GPL-3.0-or-later. The custom library has material with no general public license. KiStack also restricts logo reproduction. [45][25][7][5][6]

## Repository inventory and commit changes

**Use five separate identities: review commit, branch tip, tag commit, dependency pin, and delivered binary.** They are not interchangeable.

### Public repository inventory

The following table covers all seven repositories in the organization listing. All use `main`. The API marks all seven as `fork: false`. This flag is a GitHub network attribute. It does **not** mean that Backplane_KiCad has no upstream KiCad code. Its own description calls it a fork. No additional organization-owned fork appears in the inventory. [46][46][46][46][46][1]

| Repository | Default branch | Observed tip | Change from supplied review commit |
|---|---|---|---|
| kistack | `main` | `58081a5bdfb6513918524bbd16a42a7d13b6b1ca` | 0 ahead; 0 behind |
| Backplane | `main` | `6db0f2fb6b1dc8a0e64dec6134deab43c5495162` | 316 ahead; 0 behind |
| Backplane_KiCad | `main` | `516c414667ec7543190cbdde800dfd4179c9576f` | 0 ahead; 0 behind |
| .github | `main` | `21dd51113f8f33b2f519aecbfc3af10587bc45ad` | No supplied baseline; profile banner repository |
| Backplane_KiCad_Library | `main` | `80e296356dcde21e5453b44bb4ea7aac811c0295` | 0 ahead; 0 behind |
| Backplane_Enterprise | `main` | `42a447dcf5bb92db05a061c22272f6735e354ab1` | 0 ahead; 0 behind |
| kicad-blood | `main` | `cddb648fec478bd137f0f3a4453f9aafdf4b298b` | 1 ahead; 0 behind |

Primary comparison URLs are the GitHub API `BASE...main` endpoints. The unchanged results are direct API observations, not conclusions from last-push dates. `.github` last changed on **26 October 2026 at 21:02:04**, with the branded banner update. [20][21][22][23][3]

**Scope limit:** This is a complete visible organization inventory. It is not a complete audit of the hundreds of external fork repositories. The public preflight report links to zaydiscold/Backplane. That fork supplied relevant defect work. Other external PR branches exist. Their complete fork networks, licenses, and branch histories were not audited here. [31]

### Tags and pins

| Item | Exact source identity | Date or state | Meaning |
|---|---|---|---|
| Backplane stable `v0.17.3` | `92bb84ca5cf2cba6e54f74b407d836082d895680` | Published 2026-12-21 16:39:27 | Released application source |
| Backplane nightly `v0.17.4-nightly.20261226.1` | `84f0dddd8638cbc6a8fcdb2b2b130896f20447b7` | Published 2026-12-26 15:42:26 | Pre-release application source |
| Backplane review baseline | `0abb90ee520ee911c5fe65c9c21f9053920980e1` | User-supplied comparison base | Not either application tag above |
| KiCad `backplane-kicad-v10.99.0-bp.17.3` | `b4f63751164b43e4bf4ee8a5dc11870609b915cf` | Published 2026-12-17 02:27:13 | Released fork source; not review main `516c414667ec7543190cbdde800dfd4179c9576f` |
| Blood `18.1` | `a12fecb71bf0404a6fb4df5086725e56eb098174` | Published 2026-12-27 15:57:31 | Runtime release branch |
| Blood `18.2` application pin | `e668ecac7a4797d290696c4b49f0efb694c9aef5` | Pin update committed 2026-12-29 02:47:00 | Embedded Cargo source and optional runtime line; not Blood main |
| KiStack bundled source | `58081a5bdfb6513918524bbd16a42a7d13b6b1ca` | `deploy/kistack.lock` | Files ship with the hub; the hub does not fetch skills |
| Application library lock | `6e0ccc182c6307a6030142610316db7f45871026` | Version `2026.10.26` | **199 footprints**, 42 STEP models; not the current library inventory |

Primary evidence: stable release, nightly release, KiCad release, Blood release, and the lock files. The KiCad release separately states that it bundles the **2026.11.17** Backplane library. Do not replace that package statement with the older application lock. [26][27][16][28][15][37][17][18][16]

### Actual changes after the review bases

The Backplane history contains **316 unique comparison commits** across four API pages. The unpaginated API response lists only 250 commits and 300 files. The report therefore does not call that file list a complete diff. The full commit inventory appears below. Important EDA changes include:

| Change | Exact commit and date | Paths or interface | Status and limit |
|---|---|---|---|
| Blood 18.1 integration | `f88322d61ec8727ec1a1fe5939f0ca7ef0b1b601`, 2026-12-28 03:24:20 | `native/gpui/Cargo.toml`, `native/host/src/kicad/install.rs` | Experimental; remains off by default |
| KiCad 10 export and GerbView | PR #3264, merged 2026-12-28 11:39:21 | `kicad_export10`; viewer menu and editor header | Branch feature, not evidence of inclusion in the named application releases |
| Multi-board discovery | `c570afc3937a68e7b09c1895788fb672ad41ad08`, 2026-12-28 22:22:15 | `native/host/src/kicad/system.rs`, `boards.rs`, `.kicad_mbsch`, `.kicad_mbasm` | Hub reads and lists systems; this reader does not edit their files |
| Blood 18.2 pin | `d1f9e8fa96d475714da1d226cdae3aee079b8a60`, 2026-12-29 02:47:00 | Cargo manifests/locks, `no-blood/config.toml`, runtime install pins | Source pin is `e668ecac…`, not `cddb648…` |
| Preflight corrections | `667302a28fda8a449bad22833b1beb6f08a4d413`, 2026-12-29 06:08:18 | `gerber/iso_verify.rs`, `excellon.rs`, `bom.rs`, `bompanel.rs`, `review/checks.rs`, Lean witnesses | Main contains the merge; released application inclusion is not shown |

Blood has one new main commit: `cddb648fec478bd137f0f3a4453f9aafdf4b298b`, dated **28 December at 21:15:11**. It extends editing, routing, design blocks, imports, exports, and IPC tests. Its API patch listing also stops at **300 files**. The full changed-file inventory was not resolved. Do not treat this broad commit as a small bug fix or as the 18.2 release source. [29][29][29]

<details>
<summary>Complete Backplane comparison commit inventory: 316 entries</summary>

The date is the Git committer date. It can differ from the author date. Subjects are source wording. A subject states intent; it does not prove that a feature works or shipped. The comparison pages are 1, 2, 3, and 4.

| Commit and primary URL | Committer date (UTC) | Subject |
|---|---|---|
| `30afd41ef1d8e0309bc83b8105e596e99517a2ee` | 2026-12-27T09:54:06Z | perf(hub): cache paired projects in sidebar and eliminate DiskMap/model lock holds |
| `251fe1dc876395f5043f6c01aef0a1d026f155ca` | 2026-12-27T11:25:58Z | perf(hub): per-project far cache invalidation, async pack drops, and off-lock x_claims_fix |
| `a291eb436aed7230324c3d24540d1f57dd456567` | 2026-12-27T12:04:28Z | fix(phones): a Save in Settings, Voice sends its own box, and nothing when nobody touched it |
| `ba2f3220bd55d4392bd6c52982ae075fbd6ffe7b` | 2026-12-27T12:04:28Z | fix(phones): Settings, Voice saves the TypeSafe key |
| `2f42ee203569a4f58bf5597c1d0edc01ebbc8523` | 2026-12-27T12:04:28Z | fix(phones): the drawing editor shows what the hub has |
| `437a47ed22342fafeeac8545bccd45cae5c0fe7e` | 2026-12-27T12:04:28Z | fix(phones): sounds, quiet hours and urgent asks are on the Notifications page again |
| `7ab5ffb12d2490bd1e4f226b3aafaf0cfac1e881` | 2026-12-27T12:04:42Z | fix(gpui): what waits for one hub no longer goes to the home hub |
| `88e44185b54b6923836c2a41cce496e7c8e8ac62` | 2026-12-27T12:04:42Z | fix(gpui): Stop ends the turn it was drawn for, and files above the box come back with their hub |
| `8e4ff21d1df20ece7a8d748fd52f925fe517cfbf` | 2026-12-27T12:04:42Z | fix(gpui): the home hub takes over from a hub that is asleep or switched off |
| `dd4b3824f9147b87e87a6cd7ea02dbf2ff1a3891` | 2026-12-27T12:04:42Z | test: mark the failover tests' strings as not drawn |
| `c865239e31745ebbd1d391e877d84278dc2ffbdc` | 2026-12-27T12:04:42Z | fix(gpui): the hub the window comes back to is told of the files above the box |
| `6d3a5bbfd1e3034a7bc3996f93d781260cb2f367` | 2026-12-27T12:04:42Z | fix(gpui): each paired hub has its own list of unsent messages, and what waits can be seen |
| `306d4d3573cfafc0485d5d1b617063677fef89bd` | 2026-12-27T12:04:56Z | test(gpui): a message with a picture on a line that goes silent |
| `5bc5605084826622c5f93cdab3b57015a7f79032` | 2026-12-27T12:04:56Z | fix(gpui): a message with a picture is on the disk from the press on |
| `efcb8c859f3066475f61844ff9a92a0fbcef57ef` | 2026-12-27T12:04:56Z | test(gpui): the silent line's window test stands after the file's tests |
| `c037be8a821d58d7a5f8743babca0fbb7cad34d0` | 2026-12-27T12:04:56Z | fix(gpui): a picture that went stays gone when the window moves to another hub |
| `5021b8bed55150c9874319c70789b2d5250bdd42` | 2026-12-27T12:04:56Z | test(gpui): pictures go with their message to its hub's own list |
| `5e927930a7045af212b59e71dc5089c27d098212` | 2026-12-27T12:05:10Z | fix(gpui): a picture above the box is there again after a restart |
| `31cf470a962ae36ad4969057ee6cb34f569b4c9b` | 2026-12-27T12:05:10Z | fix(gpui): a hub picked during a move leaves nothing of the first hub with the second |
| `47a179720dc9a26ac1075a6775bccd65e9f66f3f` | 2026-12-27T12:05:10Z | fix(gpui): a window that lives on after a restart that failed goes on keeping its list of files |
| `fd4508013c5c9130021f7c387dcd75ce259a8170` | 2026-12-27T12:05:10Z | Pictures after a restart: a closing window gives its list back at once |
| `137daafec9def2a9ddd4dc2f19beb2f3145c15d9` | 2026-12-27T12:05:24Z | Push list: written only when it differs from the stored one |
| `7638caae81a663e7d6c011f5a90c0f2a0f8ff658` | 2026-12-27T12:05:24Z | Phone connection: a Settings press waiting for the disk no longer holds up what is asked after it |
| `ca8402289060b72726ee7544d9bbeee831332828` | 2026-12-27T12:05:24Z | test(hub): the slow disk of the presses' tests does not stop the runtime that reads the sockets |
| `9bed3ae7ff50e2ba4ef8eead74aacf433b4cff44` | 2026-12-27T12:05:24Z | test(hub): a press test that fails while its disk is held ends |
| `2f6ef7e60bb12fa0a389f193fa10f68963c600c3` | 2026-12-27T12:05:24Z | tests: the held disk lets go for good after 20 s, not for each waiting line |
| `bb48c66e8586818ca8108e8a61bc0f8de9f592a6` | 2026-12-27T12:05:39Z | feat: a press that waits for a silent project folder says so |
| `d4b96e5d5eea9db2eaa6c640b10305b936caee52` | 2026-12-27T12:05:53Z | fix(far): a dead socket is found in seconds while somebody waits on it |
| `ed1eef030ff6a4baf469a80624eb8c043356f038` | 2026-12-27T12:05:53Z | fix(far): a silent socket is doubted, not ended, so terminals there live on |
| `af64235a60df4a72552340834860e422fd41cc6d` | 2026-12-27T12:05:53Z | test(far): an owner without numbers does not say that it runs a request once |
| `6f82c41d0538b566be0e1d76a7ccadf08c17038e` | 2026-12-27T12:05:53Z | test(far): a line is typed only when the program there runs |
| `edabe9c44a66d9483bfa9e9cb18b30bfbb591b0a` | 2026-12-27T12:06:07Z | feat(far): a terminal on another machine outlives a lost line for ten minutes |
| `265721aadb831cc0a85ed346a0f27c9b27e32079` | 2026-12-27T12:06:07Z | kept terminals: one asker for all of a link |
| `50e83bf0ce15c04ff406aa376a595ddb56745794` | 2026-12-27T12:06:07Z | test(far): the terminal of a lost line lives on and ends after ten minutes |
| `61dc60306441260c6e0621949c5cef07e404505a` | 2026-12-27T12:06:22Z | feat(far): a phone back from the background finds its terminal on another machine |
| `df4c4b754133f30c207b41af5cc2ac4b9ee844f6` | 2026-12-27T12:06:22Z | kept terminals: quitting the app stops its terminal there too |
| `8c3da7b9280d601db064690f20b85192733e62ff` | 2026-12-27T12:06:22Z | A switch to another hub by hand stops the window's terminal on another machine |
| `27faa343c121022c8209dd4c0ea83f803d2f2dc3` | 2026-12-27T12:06:22Z | The hub switch puts the far terminal away through the terminal's own file |
| `d24f9223cfb0b44cfa0f63fed492ae698c7c569c` | 2026-12-27T12:06:22Z | A terminal on another machine is spoken of only to the hub it was opened through |
| `af2d267c75c5132b91103c0fc899d8a68716aca9` | 2026-12-27T12:06:22Z | A restart that fails leaves the far terminal's program alone; the panel says why it cannot reconnect |
| `f39576f03d9d0bae757cfe8c8c8d936f22f1baca` | 2026-12-27T12:06:22Z | fix(far): who takes a kept terminal over gets what it prints |
| `0917fd4cafe3c7e6bdcdd90ff569f9a5f589fa20` | 2026-12-27T12:06:22Z | test(far): the phone's test too types only when the program runs |
| `38735d9509b964d6d10a6539c04c9e17e989e8af` | 2026-12-27T12:06:22Z | test(far): a first line that is not counted says what the terminal shows |
| `06eb88cdc044c1140a4fd3194336a0494cb5c64b` | 2026-12-27T12:06:22Z | test(far): a machine that does not answer is away in the words an agent's message is held by |
| `55c52f558bda90433b783795e282328813dd5e35` | 2026-12-27T12:06:36Z | Browser pane: the slow window's test waits for its pictures, not for the clock |
| `7dddcceb6479c0a2ef0786aa213bc49d15348cf1` | 2026-12-27T12:06:36Z | Browser pane: pictures kept apart have their own test, and late sleeps a wider limit |
| `588a68cc46daf533467fb935d92c87e8a1e44c98` | 2026-12-27T12:06:50Z | test(web): the chat's layout check waits until the chat is at rest |
| `fde8da8059b39bc337ee1a5c50df91c82dc11bf9` | 2026-12-27T12:07:03Z | fix(gpui): what is typed goes to the place on the screen |
| `806288d44a8d4d69301b8d4b8558e7c248a3449a` | 2026-12-27T12:07:03Z | fix(gpui): a refused post goes back to its own room's box |
| `82dcefe6e2c5e50372a697079065bc63b3e45962` | 2026-12-27T12:07:17Z | fix(builds): a later build goes ahead only when it fits beside the first one too |
| `86c79234dc5334dc73823a3175aa84fda5c959ce` | 2026-12-27T12:07:17Z | feat(builds): a build outside the line is named, with the folder of its old scripts |
| `ba8e63bae61045c2ec2312793a364609ff065bde` | 2026-12-27T12:07:33Z | fix(gpui): the gateway form keeps its boxes until the hub has the account |
| `dadf2e63a028d3bdcebda28da99a99e4a8a0963d` | 2026-12-27T12:07:49Z | test(web): the requests the web client sends are held against the browser policy |
| `2b759c8fb17dd771e692d4ce78a044b58b26186a` | 2026-12-27T12:07:49Z | test(web): say what Ctrl+C in the Browser pane does today |
| `34cbfb55ed5c70936ab5fed7206125c933daa18a` | 2026-12-27T12:07:49Z | test(host): the phones' requests are held against the hub too |
| `9c66875158884b200d697deca8d7ae7fa5f4fae7` | 2026-12-27T12:07:49Z | build(web): record the typed request sources in the web manifest |
| `faee58bc5f02c6cfe0c313b3286e4bd8ff639684` | 2026-12-27T12:08:20Z | fix(host): the Usage sheet shows the budget a thread was given |
| `4b026562e4eb3da33e7bc474c783e7173e16021c` | 2026-12-27T12:08:20Z | fix(host): the budget and quota buttons work on phones and in the browser |
| `74e1292950da31c5789d29dc0f1f6d30013c42f2` | 2026-12-27T12:08:20Z | fix(host): a phone takes a thread out of its folder, and can put it in one |
| `16a424dc36575761fefa376c82e2a3ccf4e0b7bb` | 2026-12-27T12:08:36Z | fix(host): Restore to before this works on a paired phone |
| `873e67c13e9f10fdb564e6bb095e02c7720b3f04` | 2026-12-27T12:08:36Z | Classify thread.restore as denied for browsers |
| `2782245c208719b07fb1f62bd1d5dbf3cc168e34` | 2026-12-27T12:08:56Z | State: a read mark is taken in and queued for the log in one step, and nobody waits for its write |
| `91b1946504253f587e15017a9844a4f12c0442cb` | 2026-12-27T12:08:56Z | Opening an unread thread no longer waits for the disk, on phones, web and in the window |
| `af7c617883c887edd0dc4c6fc41762b557d168b1` | 2026-12-27T12:09:12Z | fix(phones): the Usage sheet says why a budget button was refused |
| `3e45681b5da473720f3d1491ba5b5affd7542c17` | 2026-12-27T12:09:12Z | fix(phones): a thread moves to a folder, out of it or into a new one, and a refusal is shown |
| `846353cdec5a909307a80eb7d406c8af8652dd46` | 2026-12-27T12:09:12Z | fix(phones): a project shows its folders, with the threads in them |
| `d1f1045fb42ba1b56022a9eebac0d30a00b55afb` | 2026-12-27T12:09:12Z | fix(phones): one question for a new folder's name, also in the iPhone's project menu |
| `c195c745805caf0352ed1100165f8ed9ed19d8f7` | 2026-12-27T12:09:12Z | fix(phones): no folders under a folded project, and a settled thread in one is dimmed |
| `d0ffbf85e2225be84b44de908eb56dc121ad31c1` | 2026-12-27T12:09:12Z | fix(phones): a refused Restore, Pin, Settle or Move says why |
| `ee032fa58756988faf9caef841a307c8cc3c2ada` | 2026-12-27T12:09:26Z | Check the project folder before starting Git for an explicit Push |
| `56665b09d135973666e4a2abd88116a25dbccf16` | 2026-12-27T12:09:40Z | test(window): a push that goes through takes only its own project's refusal away |
| `b892715898b7113e94332568432bda6616b5751f` | 2026-12-27T12:09:40Z | fix(window): a push that goes through takes its project's old refusal off the red line |
| `51e3acce02e84f878bc2b08604121488e8438b06` | 2026-12-27T12:09:53Z | test(window): words typed on the list stay with their hub |
| `63c81316251cc1a3ac5436adad45ce66e3e0e932` | 2026-12-27T12:09:53Z | fix(window): the list keeps its own words on each hub |
| `57d47b028e60cd846ff8574b946380b0a0dcd381` | 2026-12-27T12:09:53Z | test(window): the list draft's window test is for Linux only |
| `81f6e89c29dfe99f6d0a4714f6d1ce01f6c91e8c` | 2026-12-27T12:10:08Z | fix(window): after a refused open the window goes back to its last view |
| `3042fc82b1856aaa83d348ca999fd745a789c86a` | 2026-12-27T12:10:08Z | fix(window): "gone" and "not now" are two answers, and only "gone" moves the window |
| `cf238b0b36d3adb7891ff82ddbd4e3ed149523ed` | 2026-12-27T12:10:08Z | docs(window): the comment of refused_open stands at refused_open |
| `358d5b6ffe6772acd20d7fb750f403790438c57a` | 2026-12-27T12:10:08Z | fix(hub): a far thread is gone only when its deletion was seen |
| `977ae1b1adc2db14c62f287c9fffc58d33ac9dda` | 2026-12-27T12:10:08Z | feat(hub): a refused far thread says in the log which copy lacks it |
| `bb5b95b10b2a3f6e596eeca1028fdf492a4d4110` | 2026-12-27T12:10:08Z | test(window): a request to the thread gone back to carries none of the refused thread's words |
| `66a0a80f7567c860c26b4de8c5ed0959b4d5d439` | 2026-12-27T12:10:08Z | fix(window): on the list after a refused thread nothing is selected, so Send starts a chat |
| `26845096e0865ac18fe5f7fc1e1e8cef258cdd5d` | 2026-12-27T12:10:08Z | fix(window): the marks of a refused thread's pictures leave the box on the list |
| `22a9fb868bc6b05aa614a436c6adb92336516d7f` | 2026-12-27T12:10:08Z | fix(window): restore the linked thread’s own draft after a refusal |
| `6bdeb986c9655ad52a2053821a1957a5fdf9362b` | 2026-12-27T12:10:08Z | test(window): follow a refused draft across the picker, cached return and failover |
| `b05539b21e2a1eb46c70def0f587542ff1e2fd31` | 2026-12-27T12:10:08Z | fix(window): leave a refused thread’s words on its hub when switching |
| `856a0eb64ebb4fbb1bb718de69a18ef93f8ede95` | 2026-12-27T12:10:08Z | test(window): follow edited text off the list a refused thread leaves |
| `e7216e03949560b45dc4a674b98bb0bff6a92087` | 2026-12-27T12:10:08Z | fix(window): keep what is typed on the list a refused thread leaves |
| `9316827813bbbdf34574df88857c4db356f5f77e` | 2026-12-27T12:10:08Z | test(window): a failover and a return leave the list of a refused thread by Event::Moved |
| `41dc3db1c870c78eead54f6550f0344ba77f7b53` | 2026-12-27T12:10:08Z | fix(window): the refused thread does not come back with the cached list |
| `281b838154ba1b315b785e38f558dec05e521c35` | 2026-12-27T12:10:08Z | test(window): edited words over a hub change are the list's, and the refused thread has its original |
| `91b909f40f3221e734fdcb795ece2c8fbab13089` | 2026-12-27T12:10:08Z | fix(window): edited words of a refused thread go with the list over a hub change |
| `a3979c4a16b2f5be90949fd48eae49396f4bd668` | 2026-12-27T12:10:08Z | test(window): the window test of the list after a refused thread is for Linux only |
| `0e12334b9cfbe996c0d8f5b4556c95d0e607d2b4` | 2026-12-27T14:20:58Z | fix(ios): confirm Latest arrival and carry tap through upward fling |
| `34dc9b547b0841fc23d2bb3e8ff94a078ee81f6a` | 2026-12-27T14:21:42Z | Keep phone browser takeover frames steady through short pauses |
| `948518c2255439cc89b270e976f51cb6118b85da` | 2026-12-27T14:25:40Z | fix(mac): replace 3D-lipped desktop icon with clean macOS squircle |
| `376a960b82946ef89cea366e968f5d8633505e09` | 2026-12-27T15:10:10Z | fix(accounts): keep custom-provider Codex CLI login visible in Settings |
| `0c81181cb7f878da5903c02f8ac3e8455a8b04e0` | 2026-12-27T15:27:39Z | fix(sexcrandr): use matching .fab.json solder mask color and finish |
| `d3b939c7a0df6132d9e352b83efc8b8d751e4260` | 2026-12-27T16:05:26Z | perf(present): optimize ProjectsCache with far mirrors, SwarmCache, ProjRowCache swarm patch, jump, and sidebar.plan |
| `3e27f65e5d0b46eeb6c07300540e3317b4cb236e` | 2026-12-27T22:30:28Z | ci: run artifact steps in ci.yml and ci-hub.yml on Node 24 |
| `a7edfee127744141c338cbd37ce964c8945595e5` | 2026-12-27T22:30:44Z | Strip SwiftShader and Vulkan alongside staged Linux CEF |
| `2f9caec516e398d3c25fe357dac12fa12a4e7f5b` | 2026-12-27T22:30:44Z | Exclude embedded desktop font files from packaged assets |
| `3b295dab98a7fe8af07d15cd7a76d1f378fab552` | 2026-12-27T22:30:44Z | Check Linux archives for unstripped libraries and duplicate fonts |
| `dd46220c6f54292170568ae02b828f589e015dd3` | 2026-12-27T22:30:44Z | Ship current staging helpers with the bare builder and track strip changes in browser CI |
| `45f291fc1779b35f03845e7f345c3a7f244f559b` | 2026-12-27T22:59:54Z | fix(windows): allow case-only renames, deduplicate project folder casing, and accept quoted Explorer paths |
| `7107de9ac56c94aa9aacd7f8d6932b9e767f0878` | 2026-12-28T00:19:28Z | Keep plot deltas tied to the right picture and recover missing geometry across viewers |
| `b488e5552a028c1554edb65447ea0f1c2afd152f` | 2026-12-28T00:19:28Z | Exercise automatic and manual geometry recovery in the simulator and clarify plot store fields |
| `691c0eaf0780285272b64f0baa01c443bf5e81a3` | 2026-12-28T01:54:25Z | Windows: keep KiCad edits native and isolate optional KiStack placement checks |
| `0204f800d7dae6f1b97ce0952cb61c4801ab1970` | 2026-12-28T01:54:25Z | Wait through concurrent Windows setup and run the offline regression checks from host tests |
| `49286c025e2028c6b7ec3594a71844800403d9dd` | 2026-12-28T02:05:12Z | Redact personal paths, project labels and contact details from public documentation |
| `53a2b69eb8780fa0d979a0d53c5902cff5f5308b` | 2026-12-28T02:05:12Z | Redact design review identifiers in KiCad examples |
| `a11d04c94c474c0d189bab1c29aeffdd0e428a2b` | 2026-12-28T02:05:12Z | Correct hub paths, build commands, retired checks and profiling guidance |
| `38888f9b9ca465102d5f7d075521067bdfbfb61d` | 2026-12-28T02:05:12Z | Document experimental KiCad switching, unsaved edits, thread controls and idle timeouts |
| `e4a7402691adc943ea28c01fcac0b4fb3d1341aa` | 2026-12-28T02:05:12Z | Remove personal account and client labels from examples |
| `e88add19904a083b1f74e3d9069c67239de5598a` | 2026-12-28T02:05:12Z | Anonymize benchmark labels and network details and reconcile capture sizes |
| `b7d8c5bf7c01fff73a804ef91853656fb32a0a30` | 2026-12-28T02:05:12Z | Correct settings, translations, account precedence and test references after review |
| `f99625416d3ffff07e1d2a8249e89d3ab7872164` | 2026-12-28T03:02:16Z | Isolate the cross-probe test walk counter by thread |
| `641d66e91139919ac7793ecb056993b0de68026f` | 2026-12-28T03:02:16Z | Exercise swarm completion on a reconnect probe before post delivery |
| `f88322d61ec8727ec1a1fe5939f0ca7ef0b1b601` | 2026-12-28T03:24:20Z | KiCad Blood 18.1, and the Desktop, hub and phone changes for it |
| `2bbe5f150e230ad828efb37ab50c390d601c1fa3` | 2026-12-28T05:28:15Z | fix(test): prevent tests from invoking real OS file managers, D-Bus, or openers |
| `2b54a3e31e7306db172770e9a5bf87a6dc0004ef` | 2026-12-28T05:35:41Z | perf(present): cache project page across unrelated updates and optimize ppage hydration |
| `d9a806b731470605f8d9bbe8248977646c1a7df4` | 2026-12-28T05:45:31Z | feat(composer): offer the next prompt Claude Code predicts, Tab takes it |
| `53b2100c92360f6dadfd417e49de1acb11d3129b` | 2026-12-28T05:45:31Z | fix(composer): a predicted prompt is never about an earlier turn |
| `ea1c0abd33bf47e1df2bfc68c2220eb1c5cf58e1` | 2026-12-28T05:45:31Z | Suggested prompts: second review's fixes |
| `38df462b37b0c7e0078e0acc383e097d886a1803` | 2026-12-28T05:45:31Z | Suggested prompts: third review's fixes |
| `951c8e49665baee1a6703bb6576c4c398aa97c46` | 2026-12-28T05:45:31Z | Suggested prompts: a reopened far thread keeps what its reply said |
| `faec0347381572d0954f1ec42bd61f2380502b3b` | 2026-12-28T05:45:31Z | Suggested prompts: the screen audit has the module too |
| `9398c7ac3eba2d86c3aff36619bc92233fd9daee` | 2026-12-28T07:15:37Z | perf(host): batch feed get_many, optimize far_pushes/proj rows, off-lock task_end, trim sidebar state.read |
| `f20306c03b0dc8563a32dca0f4aaa2e96724fa93` | 2026-12-28T07:21:43Z | Fix compiler warnings across Rust workspace |
| `d57446d4533cbb1f8c0733c1489790ed027210ae` | 2026-12-28T08:23:15Z | fix(host): restore test-only Feed::with removed in warning cleanup |
| `baebf5270bd3bb91941e50045c121a1874e768e3` | 2026-12-28T09:25:02Z | perf(host): cache present.keys, defer thread keys/commands in delta, O(1) share::refresh |
| `b366de88e5a3026b8af6d039b109cdfe66cf1760` | 2026-12-28T09:31:23Z | Keep questions in their thread, dismiss them for good, and ask far less |
| `5da1e6354a7b9c3f50a0224612ad1115f5f4b4c2` | 2026-12-28T10:18:11Z | present/settings: read hub version from info instead of process-wide OnceLock |
| `6fe9880278dd0c4b7aa9380ddcb13f538efb9cef` | 2026-12-28T10:18:11Z | blender: explicitly unlock scene lease on drop to avoid fork/exec flock race |
| `e2d368bbcfe74b8cad2a1efbf495f4b75b546983` | 2026-12-28T10:18:11Z | gpui/launch: explicitly unlock guard lock before drop in test |
| `d797425cd0419292d96b64e37bab253dd0bb9adc` | 2026-12-28T10:18:11Z | gpui/browser_shots: wait for until_drawn to enter wait_timeout before timing |
| `2888496c31bb68d79e7c9369bb928ed4e89b2d38` | 2026-12-28T10:18:11Z | blender/browser_shots: wrap lease on acquisition and bound test wait |
| `81a959d4db906d49fbf7ec412ad7c86cd4cf6fda` | 2026-12-28T11:39:19Z | Export project for KiCad 10: a menu row with its report, and the agents' tool is offered |
| `73d7c6ac13fbe7c1751d27eab34c3ec95c060258` | 2026-12-28T11:39:19Z | KiCad 10 export: unsaved edits, the project's name, late answers, consent per thread, failed copies |
| `28272305310455950ae3f3f87550be6997039d20` | 2026-12-28T11:39:19Z | KiCad 10 export: a worktree's thread exports the design its viewer shows |
| `c8278bebed756c09071067eba31dbfaae3488d8b` | 2026-12-28T11:39:19Z | KiCad 10 export: the report of the export that is made, projects that cannot be exported, and a .part folder |
| `7b55aa13be118fba6e8d566aacdcd171b6046011` | 2026-12-28T11:39:19Z | KiCad 10 export: say that KiCad 10's own checks can differ |
| `8b2c9fe3235b0ee58a37c204387618c9d907545b` | 2026-12-28T11:39:19Z | Open in GerbView with the built-in KiCad editor |
| `6ef502e08268a8c6e57add060ab03b975d9c0a6a` | 2026-12-28T11:39:19Z | GerbView with the built-in editor: over the whole pane, also before the editor was ever opened |
| `c92ff4142e162d160522a50d992d7780e40bd355` | 2026-12-28T11:39:19Z | GerbView: files that could not be read are named in a row over the Gerbers |
| `ad1c5bd48a562ecb717e8bfd94b09112fd8286c3` | 2026-12-28T11:39:19Z | KiCad 10 export: also from the KiCad editor's header, and true reasons when it cannot write |
| `1e33df47725733630dacc5717d0654802de8eb0c` | 2026-12-28T11:39:19Z | KiCad 10 export: the lock names its owner and is free once that is gone |
| `7e9c886ba5c8bbda448d0390d97336def843fa0d` | 2026-12-28T11:39:19Z | KiCad 10 export: other ERC and DRC findings are announced before the export |
| `75be2821579f4b396a7bbdb6126cd1ee58908c5c` | 2026-12-28T11:39:19Z | KiCad 10 export: each run writes a report and a copy folder of its own |
| `de54f0791f6e68ec9ed2d028c19ec892b5b1c8b6` | 2026-12-28T11:39:19Z | KiCad 10 export: a killed run's own folder no longer takes a number |
| `bb5eff61d63a432a0dd9649881e9b4dd641b13e2` | 2026-12-28T11:39:19Z | KiCad 10 export: unfinished folders of killed runs are cleared by the next one |
| `762934ba21742d688f142175b651a7dd03117229` | 2026-12-28T11:39:19Z | KiCad 10 export: the report names hatching that KiCad 10 keeps and does not draw |
| `c6ce127e707a5578a452aa4af1aa757a7f4e3f61` | 2026-12-28T11:39:19Z | KiCad 10 export: one that is killed or whose KiCad crashes says that it stopped |
| `a6ef3e5e46df5ff2e2d0d63d84b780ee8c38f896` | 2026-12-28T11:39:19Z | KiCad 10 export: two first exports at once no longer refuse each other's new folder |
| `344b4b57ef3f2b1f50eeb285762e389674e9e896` | 2026-12-28T11:39:19Z | KiCad 10 export: a project that is only drawn differently has its own sentence |
| `f94a78246ac459ff1f84bed1d1c45bbe3d676826` | 2026-12-28T11:39:19Z | Labs: what KiCad Blood does not include, as it is with GerbView and the KiCad 10 export |
| `92589c6566316c1969aee84cbf0c6969df9e18e4` | 2026-12-28T11:39:19Z | KiCad 10 export: the group's name is marked as a comparison for the catalog check |
| `0fa08503ad22e18d4f89204e9cab7069808cf5f3` | 2026-12-28T12:03:30Z | Design history: one step at a time, and a leftover lock no longer stops it for good |
| `d28fbdcd699c924b1c202d813ddbbad03c6bb7df` | 2026-12-28T12:03:30Z | Releases: only one run prepares a tag at a time |
| `15d942d660371ecee3d39f675217de3ca3bd39b5` | 2026-12-28T12:03:30Z | KiCad installation: taking over a dead lock can no longer remove another's new one |
| `3ee9c3517c18343f43315cbb1b5dd501df29993d` | 2026-12-28T12:03:30Z | Design history's lock: never taken from an owner that still runs |
| `8288f993d6673af6be7ed0ded022052a266e363f` | 2026-12-28T12:03:30Z | KiCad installation: a test for several at a dead lock at once |
| `659fbb7ccc6155f0259964955faa6214783c2b7d` | 2026-12-28T12:03:30Z | Design history: a thread's steps run one after the other, the script's too |
| `0dc94aeed842482d1e9a9b6ef49a37f46b498139` | 2026-12-28T12:03:30Z | Design history: a Windows test for the hub's and the script's locks |
| `2cdab8b40887d65b48654da562c8825147ddbcb0` | 2026-12-28T12:03:30Z | Design history: a step waits a minute at the lock by the clock |
| `8aff05dc831c6043dc14901e5cdae99adaffb3d8` | 2026-12-28T12:04:56Z | solidcraft: only the person's unsaved edits hold an agent's call, and nothing queues behind it |
| `514d175e62cbc9648b64b0a170c7e2d149398610` | 2026-12-28T12:51:11Z | perf(host): eliminate bots.world lock-hold hotspots and rpc.privacy.ids latency |
| `90d4148748d9da2d5af090e008214564171ce399` | 2026-12-28T13:33:24Z | KiCad 10 export: also works where Cygwin's sh comes first on PATH |
| `a289daa334145cc68a6045f29f5d4d23ba8b825e` | 2026-12-28T13:33:24Z | KiCad 10 export on Windows: the finished copy is opened |
| `f794d9c819c8f2ad46813b2b7eb7047426347f87` | 2026-12-28T13:33:24Z | Agents on Windows: programs named by a path also start from Cygwin's sh |
| `3410705b2b4795f8792dea0fe84143626e48ca55` | 2026-12-28T13:33:24Z | KiCad 10 export on Windows: its KiCad counts as a program that opens its own window |
| `42e85bc55a66451161bf1ea1731054033a8ee7e7` | 2026-12-28T13:56:20Z | host test: warm folder_gone cache before rpc_reply immediate vs deferred comparison |
| `9a7c4ea367d5a32eb807529afcb7d7ea41cc24cc` | 2026-12-28T13:56:20Z | build_queue_test: remove timing races in gone, main_waits, and old_head |
| `0f8afd481bb1ddb585ef25ba2186156852155395` | 2026-12-28T13:56:20Z | host test: handle Unicode-folding APFS in a_name_can_change_only_its_capitals |
| `3da6abf8cd5249f2e2ca6c1bcb69677d37672ea7` | 2026-12-28T13:56:20Z | sexcrandr: run per-client scene_later requests in FIFO send order |
| `47bfbfb4eb4d0147935fa388fa1e7834c666f1f6` | 2026-12-28T15:06:08Z | perf(host): eliminate proj_sidebar_global_rev wipes, optimize sidebar/jump/projects, and cut bots.world mail stalls |
| `87442da25e5a8d827baa17dd00d840c27313cd5b` | 2026-12-28T16:49:55Z | Remove unused Rust helpers and a redundant task row lint allowance |
| `e5b06cb1c35d7ad45c38b1536757d36e75661409` | 2026-12-28T16:49:55Z | Drop perf and viewer helpers left behind by removed test drivers |
| `c734e19ec81d88178a36fd5829962ef62b1d963d` | 2026-12-28T16:49:55Z | Delete unused web helpers and types and regenerate the embedded bundles |
| `0a75a9bf4a6351dfaf7ea60445f2d806ad887668` | 2026-12-28T16:49:55Z | Remove superseded Android screens and unused helpers |
| `82311650617e1f19e48b75aefea6dc57e8f604d7` | 2026-12-28T16:49:55Z | Remove replaced iOS views and unused drawing and formatting helpers |
| `3c8ab640683768db43e5acdbcb2399a5e0fab7c1` | 2026-12-28T17:33:30Z | perf(host): fix present.unified.pack regression via Arc array packing and incremental jump/sections caches |
| `2c0dc7afbd1a1294341d1ba102095faf1a6b6648` | 2026-12-28T18:40:04Z | perf(host): bound page_ents_snap, cache active_only sidebar plan, optimize data projects/far_pushes |
| `3e0939457d990e59029a995364afab7bc9d374e0` | 2026-12-28T20:20:15Z | Browser: show the thread's page, and never put the start page over it |
| `a15d0901deb516686b98f8130ecce40946416aef` | 2026-12-28T20:20:15Z | Browser: find the desktop's tab by its DevTools target, and keep the agent's page when a hand-over fails |
| `83fc73cf7d3542f8b7be1761354fe029ca5e09b0` | 2026-12-28T20:20:15Z | Browser: mark a DevTools method name as no screen text |
| `55235e154d717a3b1929bf199ad695e097151479` | 2026-12-28T20:20:15Z | Browser: keep the agent's page when the desktop's own load of it fails, and guess no tab |
| `176b403caa879a86631c151b42b4ca1e881f176f` | 2026-12-28T20:20:15Z | Browser: a tab with no name is taken only where it is the only one, and a late name attaches again |
| `b82e42519964aa0fce3bcd88e840763c3b6e905f` | 2026-12-28T20:20:15Z | i18n: the phones' catalogs with Open Browser |
| `60f6089a6d2c0f109b7869cf75a8c3ae1e62141b` | 2026-12-28T20:33:17Z | gpui(tests): drive browser_shots timing tests with an injected Clock |
| `2f7c0c0fb8ba409c196bbedf5fd086c3831d615f` | 2026-12-28T20:46:48Z | Buy it: an assembled order never places a do-not-populate part |
| `4a9ad3f98fe271230567989ea3039f977baf8b4a` | 2026-12-28T21:05:27Z | browser: the page goes back to the agent by itself, no Hand back button |
| `9df42608676444139b6257ec3fe23c86974e093c` | 2026-12-28T21:05:27Z | browser hand-back: test timing, unused argument |
| `e4d6a073925038773a9df63b1ced9c8a293e540e` | 2026-12-28T21:05:27Z | browser hand-back: a waiting preview_open shows the page when its turn comes |
| `3e8af6fa3ab801ec74fa4e1bd76dfc1f0cd52315` | 2026-12-28T21:38:59Z | perf: eliminate bots.world, model.read, and view/sections tail-latency stalls |
| `ba2ccf3fe7d4795fb90ae106012c9741147b67f9` | 2026-12-28T21:51:59Z | gpui(tests): advance FakeClock iteratively across apart waits in browser_shots |
| `c570afc3937a68e7b09c1895788fb672ad41ad08` | 2026-12-28T22:22:15Z | Multi-board systems: the hub reads a project's .kicad_mbsch and .kicad_mbasm files and lists their boards |
| `e4aae5ad6df574de81903366c039982bc2027bb2` | 2026-12-28T22:22:15Z | System: a page of its own for a project's multi-board systems |
| `0f1d8afb1a09750e8720123dc4b1402ecfd81f00` | 2026-12-28T22:22:15Z | System on the web: the list of a project's multi-board systems and their boards |
| `c86a5bc77ee1889e304428d23b031524e04a403e` | 2026-12-28T22:22:15Z | System page: its tests use the standard test attribute |
| `71221dea5aac3b07a68f3bcefb708fc07a38f948` | 2026-12-28T22:22:15Z | System page: the assembly editor's own module name |
| `dac6499a5979dc3e608a7a6802bdd44571feb3be` | 2026-12-28T22:22:15Z | System page: the snapshot of the old pages knows has.system |
| `5e805c802b27786960bde5aeb529b7a89e627417` | 2026-12-28T22:22:15Z | System page: the sides come first, and systems of one title are told apart by their file |
| `8685834157bc64fb9d1ff2dc2baac962de045454` | 2026-12-28T22:22:15Z | System page: a file that cannot be read says so once, and nothing about its boards |
| `9d51bd5649b66999eef81e387d4d73e53004ad45` | 2026-12-28T22:22:15Z | System page: a comment back at its own function after the rebase |
| `140c5f5f4cacd3cbc62c7f2c93fe15b481d44c38` | 2026-12-28T22:22:15Z | Labs: a project with only multi-board files opens now |
| `b882df3ee497b072085ac2e77ee388bd949a5378` | 2026-12-28T22:22:15Z | System: a file with parts the editor does not know is not opened for editing |
| `b798ad0ab493fcd0abc923b949b52b39035aa56d` | 2026-12-28T22:22:15Z | System on iPhone and Android: the plain list of systems and their boards |
| `48f18da8b6446afebd9509bd0b9a879c4123fe59` | 2026-12-28T22:22:15Z | System: the editor itself looks whether a file has parts it does not know, also while it is open |
| `8cb487ceb1aad538c88c7cdbd8be683958dce89c` | 2026-12-28T22:22:15Z | System: a file that got parts the editor does not know is not shown for editing, also with unsaved changes |
| `56e92b3849b650ff7b5f83cb5cf8895547bddca0` | 2026-12-28T22:22:15Z | System on iPhone: every system lists its boards |
| `1c862d553e7471126bbf880def5c0cb1e11624fe` | 2026-12-28T22:22:15Z | System on Android: a board's row has a test tag of its own in each system |
| `423643d60d2ed4fb96fc715b19372223cb5f6466` | 2026-12-28T22:22:15Z | System: a press on a board does not wait for a folder that does not answer |
| `0f0c420ebf54120ebbd4a9f1f6f113b2dc9850e3` | 2026-12-28T22:22:15Z | System: the phones' and the web's file list finds boards and systems in one walk of the folder |
| `3110ceca217b89ce388768fe1bb3b30079628ef6` | 2026-12-28T22:22:15Z | System: a file nested without end is not opened, and a test holds the table of known parts to the editor's own reader and writer |
| `649d2b7c322920e2fe7b5dedbc55d5e5ccc4d479` | 2026-12-28T22:22:15Z | screen-audit: knows a project without a multi-board system |
| `633589544e9c954725cf58bd3baba928ac840c4f` | 2026-12-28T22:22:15Z | System: its tests use the repository's temporary folders |
| `9c909cc600e8222dad5248205a44a8053993e988` | 2026-12-28T22:22:15Z | System: the test of a silent folder waits for the page to say so |
| `6be7777657571907fca8cf079444beb99fda9803` | 2026-12-28T22:55:48Z | cargo-q: use portable one-file-system rm helper and report cleanup failures |
| `38d375618e72740d5dd1b7557ca8ea711b681069` | 2026-12-28T22:55:48Z | far: do not treat filesystem paths containing ~ as far link ids in params_link/params_local |
| `69dc4811459913da7b60de7c7ff252646920c6b7` | 2026-12-28T22:55:48Z | solidcraft: do not treat local project paths containing ~ as remote targets |
| `9629846b332f8aa7a5cddb4427128b08e95f281f` | 2026-12-28T22:55:48Z | files/reach & picker: return cached known() immediately past deadline and fix Windows test paths |
| `bd39152a4c8dd8741a7b7c6a4fc7b0e464b93323` | 2026-12-28T22:55:48Z | tool_wait test: verify killed tool and child exit on Windows without POSIX SIGTERM trap |
| `1853bde6075c8e8cae487fd35f105a4f4fed3533` | 2026-12-28T22:55:48Z | accounts_io: preserve ConPTY row breaks in strip_ansi and run setup-token stand-in on Windows |
| `04b0fd2a00c9d819fe99130373f67a908c160d97` | 2026-12-28T22:55:48Z | Use Windows-compatible fixtures in the clone and carry tests |
| `ffbb5c46a87edd23055646983c41d6ef5eb1c6a3` | 2026-12-29T01:25:04Z | Include the stable archive verifier and updater public keys in the publish checkout |
| `75793cacfd4db2bdbf63f5e2bb26d892ba6073e6` | 2026-12-29T01:34:44Z | Prepare 0.17.4: persist installation identity before sending and gate packaged release telemetry |
| `c980edfaede4b3f74efd0f89bb29204e618444d9` | 2026-12-29T02:19:41Z | perf(host): fix ProjRowCache swarm patch, defer shown.usage, and Arc-reuse sections in view.delta |
| `d1f9e8fa96d475714da1d226cdae3aee079b8a60` | 2026-12-29T02:47:00Z | Pin the embedded KiCad Blood editor and optional runtimes to 18.2 |
| `659ee73675ea6f25560d2afa010756818c24ccb2` | 2026-12-29T03:29:40Z | Require working packaged telemetry for every release and nightly |
| `c9c89742b8f8ce06491877c5f0d716ae37218f56` | 2026-12-29T04:43:28Z | perf(host): cache section Arcs by row version and drop deep pack walk |
| `8f56f60871a4afcd5aacc8e027f3852522d11d81` | 2026-12-29T04:47:23Z | fix(ios): dismiss keyboard interactively when pulling down in rooms |
| `bed95cdcc951ae2e169e2b0bf9b871fa44f60954` | 2026-12-29T04:59:33Z | android: allow entering hierarchical schematic sub-sheets |
| `3898b71c06628e326204f41e5790de41531b6945` | 2026-12-29T05:12:16Z | ci(release): serialize hosted release LTO builds and add Linux swap/disk headroom |
| `e2ccb1734fa25c1ee62c99cde7bd8f15c1ef8dc2` | 2026-12-29T05:25:37Z | Crew: refresh bot thread rows on reconnect |
| `29fe2db77f9922c9aaf6626ef12c3e844141e602` | 2026-12-29T05:36:14Z | Save onboarding provider and account together after validating the selected login |
| `4b7b7313c75f44637730271542078d9fb059fc87` | 2026-12-29T05:36:14Z | Web setup: draw the three steps, tools, agents and accounts, the project and the bots |
| `56543b77bb4e056913d299f0a73efb949e925f78` | 2026-12-29T05:36:14Z | Detect both KiCad engines and expose five hardware tools with verified installs in setup |
| `3743c7f4426841ec332262dece83994af17982a3` | 2026-12-29T05:36:14Z | Persist the suggested account on desktop Web Continue as well as explicit star picks |
| `627c939e2e1e162d41dc241d906934e9e46dce81` | 2026-12-29T05:36:14Z | Desktop setup: draw the three steps, with tools, agents, accounts, the default star and the gate |
| `c5a860605ac07c4837b381ce41ea039cc44ecb7c` | 2026-12-29T05:36:14Z | Desktop setup: keep the cloud computer's price beside the press that makes one |
| `cb3fcadd35ef93db1b55b039ff06d71dca3bed5d` | 2026-12-29T05:36:14Z | Setup is three steps in the hub: tools and agents behind a gate, a project, and bots |
| `609c325e1b35cb303248cf72a980c1ec4588f1ad` | 2026-12-29T05:36:14Z | Desktop setup: end inside the new project, say each state once, and keep blue for what matters |
| `20eea363ce0f437ee05de0a521d93ac3f20a93e8` | 2026-12-29T05:36:14Z | Web setup: follow the hub while it is open, so a sign-in or an install opens the gate, and walk it against a real hub |
| `1d0b54b605401b5b3708540ad19cee50185c8ca9` | 2026-12-29T05:36:14Z | Web setup walk: check that the new project's thread is the one open |
| `11f5a2263cf28ad1547e181e109e983d8c30a6d6` | 2026-12-29T05:36:14Z | Setup in Spanish and Japanese, and the web walk covers Finish later and both languages |
| `44c6132180c8b23682fc1f6873b286532a00928e` | 2026-12-29T05:36:14Z | Desktop setup: every word goes through the catalog |
| `45dfe22f354addc2650a967b9f93b6ab57b50d28` | 2026-12-29T05:36:14Z | Setup words: Checking in Spanish and Japanese |
| `fc4590d7df34605e12e273d58bddcf0ac9572f3f` | 2026-12-29T05:36:14Z | Desktop setup: Working and Set up on an agent's card mean the state in every language |
| `31dc7dab04a75b7baead08c966d68f4d60bb27ca` | 2026-12-29T05:36:14Z | Update onboarding E2E Xvfb harness and docs for 3-step flow |
| `86c3d522428bd548806ee6cc313eb9d6ac5fb831` | 2026-12-29T05:36:14Z | Onboarding backend: support adding another account, project create errors, and instant hardware refresh |
| `4e4ec6e44786df685f76df4ef95033aade822fc3` | 2026-12-29T05:36:14Z | Setup: remove what the old steps left unused, and say an account's login once |
| `4a4451feafecfcb1ec3d0ef5cc5f0e748ebf5fe8` | 2026-12-29T05:36:14Z | Web setup: open the Enterprise sign-in page from step 1, and let Esc go back from its form |
| `b14edbdec801cc7b9e6f006ed25200e3512449c7` | 2026-12-29T05:36:14Z | docs/onboarding.md: use Settings, About, Setup & migration path |
| `3be3614723f2b9e190536db4953feb699fa671a4` | 2026-12-29T05:36:14Z | Setup: the Enterprise form closes once signed in, so the agents behind it can be set up |
| `0801444cfd45b0d9123f45f730b7e58e846f3345` | 2026-12-29T05:36:14Z | Web setup: carry the translation of Show, for the Enterprise row |
| `1ff079c4f94c34ed36d2f47749d07b51b9389e42` | 2026-12-29T05:36:14Z | Setup: install every agent, start from an example, and pick the first bot's cat |
| `9cb9addf0835d37c18b1dc3ae0e9e30d8d5e17a5` | 2026-12-29T06:07:18Z | fix(windows): resolve hub CI test failures, stack overflow, and slow-reader deadlock |
| `667302a28fda8a449bad22833b1beb6f08a4d413` | 2026-12-29T06:08:18Z | Fix KiCad preflight net-tie bypass, non-plated drill cuts, and pooled BOM shortages |
| `216e314b2847da4008b9495aeedfc9e7176538fb` | 2026-12-29T06:09:30Z | Browser: keep the agent's live tab when a pane opens or reattaches |
| `af797af3b2318f566980524f3080adf1db1a3679` | 2026-12-29T06:10:48Z | fix(git): skip vanished untracked design files during post-turn commit |
| `a89a248845b77e66d9cf5e7260dede2da8de6bd8` | 2026-12-29T06:10:48Z | fix(fab): preserve design rule severities in SetBoardDesignRules |
| `daf235de97f06e4dd73c5ae9f398c1a4ce8f2789` | 2026-12-29T06:10:48Z | fix(gpui): resync SolidCraft pane placement on ready state transition |
| `1c64699eb683a4671e970e71c781b97c4bf41307` | 2026-12-29T06:10:48Z | fix(gpui): add tooltips to truncated NEEDS YOU lines and show swarm need banner |
| `4e72807553ab2aa3e674c49e707ea30103c94b70` | 2026-12-29T06:10:48Z | fix(filelink): normalize Windows paths in allow/allowed checks |
| `e8660931719dc9784e1043470d9ccc2dc206ddbc` | 2026-12-29T06:10:48Z | fix(agents): treat Codex thread/resume list_turns -32601 as lost session |
| `7883af7c74fff62f14143fa99f7e6b55d6180327` | 2026-12-29T06:10:48Z | fix(accounts): preserve cached default login and stale allowance on transient CLI probe errors |
| `64da5c080bb7a6748829ac19ddbc7b6577379e34` | 2026-12-29T06:10:48Z | fix(solidcraft): discover mechanical/ designs and expose tools for mechanical/ and cad/ folders |
| `e5899a7e48f556702e645ebb82d9adba0c2bbaa2` | 2026-12-29T06:10:48Z | fix(snapshot): exclude .backplane on existing repos and preserve turn index across non-gitignore commits |
| `1135e44cf5d06836b3c0adb784999e8ebe8cf07b` | 2026-12-29T06:10:48Z | fix(gpui): strip maximize/minimize and sync Win32 embedded child bounds |
| `762c0a45a5790d16b0ad42f17ee5635696dab744` | 2026-12-29T06:10:48Z | fix(agents): skip HistJob::End when turn fails before jobs_start |
| `d9e1e3d8c3870f043f494a164c2ed9684f02f1d9` | 2026-12-29T06:10:48Z | fix(kicad): preserve existing netclass priority on partial netclass edits |
| `a76887244d7457b046903a1b8a41072fa3b14a8e` | 2026-12-29T06:10:48Z | fix(usage): apply model repricing to thread budget spent so it matches usage totals |
| `1f66faef0f7efadbe9922ff429436a66c02c0958` | 2026-12-29T06:10:48Z | fix(sidebar): surface orphaned running task children whose parent is not live or pinned |
| `c5fdccd1613ea5847fb6f782bb98dfa16711b574` | 2026-12-29T06:10:48Z | fix(review): audit off-center CPL centroids against pad groups |
| `d9ce356d01168c725db9ed5c992c136b874b6c57` | 2026-12-29T06:10:48Z | fix(order): validate assembled BOM LCSC grouping and quantity consistency pre-quote |
| `a05de432c12e46320e6711988412611a8d148d28` | 2026-12-29T06:10:48Z | docs(skills): add CPL centroid audit, grouped BOM/SMT stock, and keepout semantics |
| `342b118fa5615b7129091586aa163ba25ac32c28` | 2026-12-29T06:10:48Z | fix(gpui): clear transient refusal banner on navigation and add dismiss button |
| `cb8e375dff47cd2e7392edec09a9426502507ffb` | 2026-12-29T06:10:48Z | fix(windows): suppress sandbox console popups and background PowerShell windows |
| `9d177518aadabfd154c6f2ca0ad96b09da7b2b66` | 2026-12-29T06:10:48Z | fix(pr-sweep): address cross-review findings across ported community PRs |
| `11b43d7baedc3f8fe5d87bfedbd05d629253fd9c` | 2026-12-29T06:37:17Z | Add a secret cat lounge under a bot's Settings, on the desktop and the web |
| `a7b33512966cb9ac09525a5d92df3963c9667c45` | 2026-12-29T06:52:04Z | perf(host): eliminate TimelineCache invalidation storm, ppage deep-clones, registry digest clones, and bots.world lock holds |
| `46ce524d333eda5bc3a76d1a7995eccc523289b8` | 2026-12-29T06:52:33Z | fix(mailroom): preserve 20-turn launch report suspension warning in cards |
| `95724bb3afafa3c8d8b1a39adc52521c528c04a5` | 2026-12-29T06:57:12Z | fix(windows): native PowerShell Codex installer, npm shim unwrapping, and UNC path matching in onboarding |
| `48a1839762eac3d64326f67a820b30f67d56ac85` | 2026-12-29T07:15:21Z | Notifications: add volume control for alert chime across hub, GPUI, web, and mobile |
| `8f89f2ebabea11bb2b061d9b1914551cdf2609ad` | 2026-12-29T07:27:40Z | fix(macos): resolve Homebrew FreeCAD/Git from app launches and fix sha256 test fixtures |
| `e99d610a964b6c6b442b748dd23ec1cb3ef4faef` | 2026-12-29T07:47:46Z | Tests: the closed browser socket has to refuse before it is bound again |
| `a14ad94784315c077f19af059b2ecd2af56008f5` | 2026-12-29T08:07:03Z | fix(phones): a refused Snooze, Hide or project menu press says why |
| `f2ee5a346c2d44568ae88bda2093944239e50c9f` | 2026-12-29T08:07:03Z | fix(phones): section heads, folds and a group's name show a refusal, and the badge sheet has a line for it |
| `897a721afdc247b38a26eabe7325258e0cf165c3` | 2026-12-29T08:07:19Z | Port SolidCraft 0.76.0 across the runtime, MCP session and CAD viewers |
| `535539653af621a0ce37fe6eab7e0deee0a5f1bf` | 2026-12-29T08:07:19Z | Target the local co-edit fixture and verify deferred Keep Editing leaves its revision intact |
| `c6d80fc93ae51704978d37667890806f4b6709f7` | 2026-12-29T08:07:19Z | Keep absolute SolidCraft project paths with tildes local on Windows and Unix |
| `9da19326020278659ea2ad49888143d58e1c6689` | 2026-12-29T08:07:19Z | Preserve clean SolidCraft designs on close and recover partial STEP XML assemblies |
| `599325c417377023bd60f974bc1690a7475643c6` | 2026-12-29T08:07:19Z | Use a real format 95 document and wait for the active tab in close coverage |
| `01233f607f55f0081d15cb6787cd8b182f30b99c` | 2026-12-29T08:07:35Z | test(design): a deleted design file does not stop the off-branch records after it |
| `ee9a9dc1bccce29025bd403da48dc972d6e38e70` | 2026-12-29T08:07:35Z | fix(design): a deleted design file does not stop the off-branch records after it |
| `4f40b990cd133cec77d04aed1caf69964dab3fda` | 2026-12-29T08:07:50Z | test(git): a temp file of a write under way is in no snapshot and no commit |
| `c82acc2b2a2707e8a518aeca8c1b133d71559bf7` | 2026-12-29T08:07:50Z | fix(git): leave the temp files of a write under way out of snapshots and commits |
| `a5d0d069a198609cc75fd5ec1707d0790091b1b6` | 2026-12-29T08:08:05Z | test(mirror): what a push's writes on the owner must hold: flushed together, named in order, folders once, somebody else's save kept |
| `15e99beaa0f38230517a6e3c94ab38c97232ab40` | 2026-12-29T08:08:05Z | perf(mirror): the owner flushes the files of a push together, and a save made meanwhile is kept |
| `e98c66d3f19b6bb5d562d64c6cd95b7156dee666` | 2026-12-29T08:08:20Z | test(locks): a helper that waited keeps its lock, and says so when it lost it |
| `d084c332c72fa5d1eb79e82e089b98c85d4d995d` | 2026-12-29T08:08:20Z | fix(locks): a shell helper that waited keeps its lock, and says so when it lost it |
| `e9d06f40fdf73cc49545ba443c58fbdbb0db4d48` | 2026-12-29T08:08:37Z | test(hub): other tests' sidebars beside the test of the paired projects' rows |
| `9a6b29d2bdaae7657718f17441e4e18a0f7f0982` | 2026-12-29T08:08:37Z | test(hub): each test has its own sidebar caches |
| `c5b25bda6226da0ac8f06946d9c6e951c986b366` | 2026-12-29T08:08:37Z | test(hub): the busy thread of the stuck test goes by its own CPU time |
| `816a0f70174db33eaffd9d0feaa9061be64a725d` | 2026-12-29T08:08:37Z | test: a line that is still being opened is no line left over |
| `c305172dcb1d4cbe16c0e5123024f1c28206f7d4` | 2026-12-29T08:08:53Z | test(far): a file and the keys beside it on a slow line between two computers |
| `19834e1c536fa9ebc4cd6e88394e9de224fd9717` | 2026-12-29T08:08:53Z | fix(far): a large file over a slow line comes whole, and keys do not wait behind it |
| `a1f929090d301d254cc1584ce6289dd9ff020af4` | 2026-12-29T08:08:53Z | test(far): the viewer's copy of a file on another machine, over a slow line |
| `ada454e7bbc01a64fbe68330751fdc1e7bfa57c6` | 2026-12-29T08:08:53Z | fix(far): the viewer's copy of a large file comes whole over a slow line |
| `348ac27490f2f84e7f036a922f6adcf378fb094c` | 2026-12-29T08:08:53Z | test(far): what else is asked for beside a large file does not hide a slow line |
| `b3699005e44a6f3180b18f6e5f4fb7cf3d761f34` | 2026-12-29T08:08:53Z | fix(far): a slow line is found also when something small is asked for beside a large file |
| `bdb1ed273afe29f04ebdf4a712ae988731941a88` | 2026-12-29T08:09:12Z | fix(hub): a window hears its news while a room's members are woken |
| `b29454157651bdf52154dedd580cdcbbbfa5ec17` | 2026-12-29T08:09:12Z | fix(hub): a window that shows a room hears of the waking four times a second at most |
| `c75ddf289d8f11b7f80f49aa99c37f2a51597b55` | 2026-12-29T08:09:12Z | fix(hub): words to a room's member still come after the post they were sent behind |
| `6db0f2fb6b1dc8a0e64dec6134deab43c5495162` | 2026-12-29T08:09:39Z | fix(hub): an answer from another machine that comes at once is not lost to the view that asked |

</details>

## Architecture and functional capabilities

**Backplane is a local orchestration application with several EDA engines and interfaces. It is not one deterministic solver.** The engine boundary matters more than the top-level product name.

### Processes, crates, CPU, and GPU

The Rust hub is `native/host`. It owns events, file watching, agent processes, Git state, and helper processes. The guard is `native/guard`. Desktop uses GPUI. Web, SwiftUI, and Jetpack Compose clients connect to the hub. `native/step2glb` uses C++ and Open CASCADE. This architecture supports local work; Enterprise is a separate control plane. Its README also describes a local setup with mock external services. These are upstream architecture statements, not independent deployment tests. [45][47][24][24]

The host workspace names six internal crates: `bp-md`, `bp-bundled`, `bp-plat`, `bp-kicad-core`, `bp-prof`, and `bp-placement`. Other first-party Rust packages include the hub, GPUI client, guard, voice helper, `bp-wasm-core`, the `gerber-iso` harness, and the `kipc-probe` test helper. `bp-prof` is a development profiler. Release CI is intended to reject it. The pure placement engine uses Rayon; this is CPU parallelism, not proof of GPU placement. The GPUI manifest separately identifies graphics backends and an offscreen Vulkan 3D context. [38][48][49][50][51]

Blood separates its parser, document, scene, FFI, CLI, and IPC packages. `kicad_doc` is the only mutation owner. The scene is derived state. Coordinates use integer nanometres. The documented save path replaces edited spans and keeps unknown tokens. This design is useful, but it does not prove every parser or writer correct. [4][4][4][4]

### IPC and transaction limits

Backplane uses NNG and protobuf IPC. It starts one headless server per project, with a pool limit of **two servers**. Runtime descriptors define the schema. Without a descriptor, only Ping and GetVersion work. A linked-worktree write can require explicit `main: true` or `thread_copy: true` on each call. Reads default to main. A caller must not read one copy and mutate the other by accident. Primary paths are `native/host/src/kicad/{ipc,kserve,kipc,project}.rs`. [34][34][34][34]

A `kicad_edit` batch is **not a database transaction over all effects**. The driver validates the full operation list first. Item edits use commits. Net classes, rules, refills, imports, and some settings can survive rollback. A read after an edit can close a commit boundary. An uncertain result can set `replay_unsafe: true`. Inspect the document before any retry. [14][14][14][14]

### Capabilities and limits by workflow

| Area | Observed implementation or official claim | Important boundary |
|---|---|---|
| Placement | `bp-placement`; local solve from a snapshot and specification; `place_board` applies poses | Use a clean, saved, unrouted board before tracks, vias, or pours. Fixed poses and locks need readback and DRC. It is not RF or manufacturing sign-off. |
| Routing | Hub `kroute.rs` uses grid A*, 45-degree moves, geometry checks, and straightening. The fork also has SketchRoute. | Default budget is 60 s. A search-window failure does not prove that no route exists. Partial output is normal unless atomic routing is requested. |
| Pours | KiCad performs refill after affected edits. Blood implements its own polygon and zone engine. | Total copper area or region counts do not prove equal boundaries. Teardrop order can change clearances. |
| DRC | KiCad checks follow edits; review can obtain stock KiCad as a second opinion. Blood has full and incremental checks. | Hub routing geometry does not model every custom rule. Reference DRC caps hide some findings. |
| Schematics | Hierarchy, symbols, pins, local libraries, connectivity, and ERC are present. | Blood 18.1 had missing-sheet-component failures. 18.2 still has explicit path and legacy-format limits. |
| Libraries | `lib_search`, `lib_inspect`, table reload, library authoring, and layout replication are documented. | A library ID is not enough to establish that a symbol was placed with its full definition. Licenses differ by asset. |
| DFM and BOM | Review checks fab limits, outputs, placement files, stock, lifecycle, and pooled demand. | Mechanical wall and radius checks can be agent-judged. A missing parts lookup is reported separately and does not itself change the verdict. |
| Review and UI | Shared findings, board/schematic anchors, history, cross-probing, phones, and System lists | Agent-judged findings stay separate. UI visibility does not prove a saved design passed checks. |
| 3D | STEP conversion, GLB, assembly, fold previews, and a separate renderer | Blood model conversion still has refused and invalid cases. Keep model and helper versions with each result. |
| Simulation | ngspice through `kicad_sim`; fork CPU/OpenCL electromagnetic simulation; Blood ports the solver | Numerical comparisons cover named devices and cases. They are not broad hardware qualification. |

Primary technical documents: `kicad-edit.md`, `design-review.md`, `kicad-sim.md`, and Blood's `PARITY_MATRIX.md`. [14][14][14][14][35][35][33][36]

### Stock KiCad 10 is not the current fork baseline

There is a material documentation conflict. `BACKPLANE_IPC.md` still describes a **stable 10.0.6 base**, stable native formats, and an unavailable stackup update handler. The bp.17.3 release instead identifies upstream commit `261e1b10f3e24282078273705a289f0c57aa6fd9`. Blood's parity ledger identifies this as a **10.99.0** base, with board format **20261031** and schematic format **20261130**. Use the release source and matching code for version-specific decisions. Do not apply the older contract to every current feature. [52][52][16][33]

The fork adds headless IPC, SketchRoute, multi-board and rigid-flex operations, CPU/OpenCL simulation, and other extensions. Stock KiCad compatibility can require a downgrade copy. PR #3264 reports losses before export, requires confirmation, refuses some unsafe conversions, and writes to a new folder. It does not promise that stock KiCad will produce identical ERC, DRC, or pictures. [16][16][30]

### Earlier capabilities that release notes can hide

The floorplanner already has a person-approval gate. `plan_route` refuses unapproved work. Component groups and route corridors are not new whole-board autorouting guarantees. The older SketchRoute benchmark also shows a speed/quality tradeoff: the hub often made shorter routes and used fewer vias, while SketchRoute was faster. [53][9][9]

Formal checks already cover geometry, graphs, creepage, schematic refinement, and engineering bounds. The proofs apply to an intermediate representation. Rust equivalence is tested, not proved. Extraction uses bounding rectangles for pads, two chords for arcs, and a default 1 mm component height unless a rule overrides it. This is not a proof of complete physical-board correctness. [8][8][8]

## Tests defects and benchmarks

**Treat every numerical result below as an upstream report unless marked as a third-party report. No upstream program was executed for this review.** No board, footprint, model, or source implementation is reproduced here.

### New defects and corrections

1. **Preflight false passes — third-party report, then main correction.** Issue #3259 was opened on **28 December at 09:19:17**. A **0.5 mm** added strip bypassed a net tie, yet the old audit certified it. A **1 mm** non-plated hole across a **0.2 mm** track also certified. Three populated BOM lines across five boards required **15 units** from stock of **12**, but line-by-line checks could pass. The reporter stated **20 standalone tests**, **14 Lean witness files**, **84 KiCad replay checks**, and **3,168 host tests with 51 ignored**. These totals belong to that report, not to every current build. PR #3295 merged the correction the next day. [31][31][31][43]

2. **Windows zone refill — unresolved third-party report.** KiCad issue #56, opened **28 December at 06:23:08**, compares stock **10.0.8** with fork **bp.17.3**. Of eight flagged zone pairs, six gaps were below the requested **0.20 mm**. Two pairs overlapped on different nets. The reported overlap areas were **0.025614 mm²** and **0.022069 mm²**. DRC correctly detected the errors. The source project is private. There is no standalone public reproducer, and the report does not isolate an upstream or fork cause. Do not call this a proven DRC false negative. [32][32][32][32]

3. **Blood hierarchy — released correction with remaining limits.** Blood 18.2 was published on **29 December at 02:05:38**. The DLL test for 18.1 returned only **R1**, not **R1 and R7**. The correction covers plain child-sheet paths, Windows shares, and some project variables. A live 18.1 editor was not tested. Nested variables and environment variables in sheet filenames remain unsupported. Missing sheets can still cause a successful but incomplete CLI export with warnings. [19][19][19][19]

### Benchmark register

| Result | Denominator and method | Exclusions and reproduction limit |
|---|---|---|
| Placement PR #2830: **13.31 → 1.43 s** at 300 parts | Generated boards; two threads; five alternating runs per side. Separate 300-board pose comparison; 10,000-board comparison run once by hand. | Timed read, solve, and score only. Excludes KiCad open, apply, and DRC. No end-to-end, Mac, Windows runtime, or real-board validation above about 70 parts. The 600-part old result has only one run. |
| Router PR #2957: straightening **64.7 → 4.2 s** | 27 picks of eight nets from nine demo boards; three alternating rounds; **162 runs** had identical tracks and vias. | Whole routing CPU improved only **340 → 266 s**, or 1.28×. Not a whole KiCad edit. Busy machine. The retained PR text says not landed, so it is not used here as proof of shipped behavior. |
| Historical SketchRoute comparison | Seven cases; **six** have known completion targets. Four of those six completed fully with the stated settings. | 17 November, machine load near 78. The seventh dense case has no known finished answer and is excluded from the completion target. Some results add DRC findings. |
| Blood DRC parity | **374/374** readable QA reports; original cache **28,197/28,197** findings; upgraded cache **28,266/28,266** | One fake-board fixture is invalid. Clearance and unconnected reports cap at **499** each; other types at **199**. General messages and measured distances are outside the stated comparison. Extra findings above caps remain unverified. |
| Blood CLI timing | Median of **three cold runs**, commit `2f6ecde`; three named project boards for exports | `--version` **131.17 → 0.32 ms** is startup, not design processing. Export speedups apply to those inputs and formats, not all EDA work. |
| Blood zone comparison | QA **755/769 fills** on 193 boards; demos **312/319** on 24 boards; real boards **1,701/1,742** on 283 boards | Shape comparison uses a stated area threshold. Small corner and teardrop differences remain. It is not byte identity or global clearance certification. |
| Gerber historical benchmark | **12 synthetic cases**, five real boards, and 12 injected faults in three certified exports | Exact check found 12/12 synthetic and 12/12 injected results. Raster comparison answers a different question. DRC was inapplicable to nine post-export faults; three pin-exchange checks were not run. |
| Simulation baseline | Eight generated-project tasks × three runs = **24/24** passes, 17 November; Fable 5.2, medium effort | Model-driven task benchmark, not solver qualification. A blocked proprietary model task passed by stopping and asking. Results include shell use and model discovery. Do not interpret 24/24 as 24 successful physical simulations. |

Primary URLs are placement #2830, routing #2957, routing benchmark, Blood parity, Gerber benchmark, and simulation benchmark. [10][11][9][33][33][33][12][13]

### Test coverage and proof boundary

The public test paths include `test/kipc_bench`, `test/ksim_bench`, Blood `test/parity`, `ffi/tests`, and the Lean verification scripts. Many tests use stand-ins. Others need a real KiCad runtime, the exact symbol and footprint libraries, fonts, a Blood compiler, a GPU, or external project files. The formal EDA real-board inputs are not in the repository. Thus, a test path is not evidence that all readers can reproduce the reported result. [14][36][33][8]

The current Gerber document reports **35 audited theorems** and **14 witness files**. It also explicitly excludes the parser, float-to-nanometre conversion, convex decomposition, and X2 reading from the proof. Rust/Lean equality is not proved. Keep this trusted front end in the risk register. [12][12][12]

Blood's electromagnetic report covers **42 CPU solves** and **334 RTX 5080 solves**, with stated sample tolerances. It excludes Mac, Windows, AMD, and Intel GPU validation. The CPU/OpenCL result is useful evidence for those cases only. [33]

## Licenses and reuse

**Do not use a repository badge as a license manifest.** Public access, publication approval, and permission to redistribute are different things. This section is a reuse screen, not a legal opinion or a complete software bill of materials.

### Repository and first-party crate boundaries

| Repository or package group | Evidence-backed terms | Reuse action |
|---|---|---|
| Backplane first-party code | Top-level MIT statement. Host workspace contains the six internal crates listed above. Most inspected package manifests have no separate license field. | Preserve applicable copyright and permission notices. Review copied code and linked dependencies separately. Absence of a manifest field does not cancel the root license. |
| `backplane-hub`, GPUI, guard, voice, WASM core, Gerber harness, IPC test helper | First-party packages under the Backplane tree; no separate complete dependency-license audit established | Treat root MIT as the starting point for original code only. Do not extend it to vendored or linked code. |
| Backplane_KiCad | GPLv3-or-later combined work, with per-component notices | Distribution needs a GPL compliance plan and corresponding-source review. Keep component notices. |
| kicad-blood, including engine and Rust editor | GPL-3.0-or-later; no permissive rewrite claim | Do not treat a language port as a clean-room reimplementation. Review a linked application as a combined work. |
| Backplane_Enterprise | README states MIT | Enterprise crate-by-crate dependencies and bundled deployment images were not audited. |
| kistack | Permissive software grant with notice retention; explicit American Embedded logo restriction | Do not label the whole package unqualified MIT. Obtain written permission before logo reproduction. |
| Backplane_KiCad_Library | Mixed provenance; no blanket license | Exclude unlicensed custom material until rights are clear. |
| `.github` profile assets | API has no detected license; profile contains brand assets | No general reuse grant was established. Do not copy the banner on the assumption that it is MIT. |

Primary files: Backplane license statement, KiCad LICENSE.README, Blood LICENSE.README, KiStack LICENSE, and library LICENSES.md. [45][38][25][7][24][6][5][46]

### Bundled and adapted components

- **Open CASCADE 7.9.2:** `native/step2glb` links it statically. The notice specifies **LGPL-2.1 with the Open CASCADE exception** and gives source and relink instructions. Do not assume the exception removes every LGPL duty. [54]
- **Blood fonts and geometry:** Newstroke has GPL-2.0-or-later, MIT, and OFL-1.1 parts. Clipper2 uses Boost Software License 1.0. FreeType uses its FreeType License or GPL-2.0. Vendored Rust crates keep their own license files and origins. Boards and schematics made with Blood are expressly outside Blood's software license. [7][7][7][7][7]
- **KiCad third-party source:** the retained notice lists Apache-2.0, Boost, ISC, MIT, BSD, BSD2, GPLv2-or-later, Zlib, public-domain, CC-BY-SA-4.0, and CC0 material. For example, demos use CC-BY-SA-4.0; specified simulation fixtures use CC0. The notice lists `picosha2` under both Boost and MIT headings. This is a notice-level inconsistency; inspect that component before reuse. [25][25][25][25][25][25]
- **Library assets:** generated passives and copied STEP models retain **CC-BY-SA-4.0 plus a design-use exception**. Custom mounting holes and their generator have no selected general public license. Shoggoth publication does not establish a transferred license. DejaVu has a retained font license. The Berkeley Mono font is not included; outlined brand marks remain a trademark matter. [5][5][5][5]

**Missing license evidence:** This review did not complete every transitive Cargo dependency, every vendored crate, every native runtime library, Enterprise crate, installer payload, model, or font. It did not verify every exception against the built archives. GPUI/CEF, Bun, SolidCraft, FreeCAD, ngspice, wxWidgets, and the external renderer need package-specific checks before redistribution. No blanket clearance is given for those components. The current README's MIT label is not sufficient evidence for that clearance.

For a clean-room project, keep two roles separate. One team can write behavior requirements from public interfaces and documents. A separate team can implement from those requirements. Keep source provenance, contributor declarations, and asset rights. Do not copy upstream source, footprints, boards, models, artwork, or test fixtures into the new product without a separate rights decision.

## Clean-room techniques

**Rank by safety value first, then reproducibility, then speed.** These are proposed independent techniques, not claims that upstream code can be reused. All run locally. None requires telemetry, a cloud service, or an unverified AI mutation. The tests below are proposed acceptance tests; they are not measured results.

The evidence favors strict boundaries: Blood documents span-preserving edits, Backplane separates some pure geometry, and the latest defects show the need for hierarchy and inventory completeness. The ranking does not repeat the earlier review's Gerber proof, interval certificate, contact-site search, lease, FDTD, waveform, or STEP-detail proposals. [4][4][14][19][31]

| Rank | Independent technique | Deterministic contract | Falsification test |
|---:|---|---|---|
| 1 | **Lossless edit patches with unknown-token retention** | Parse known fields but keep all original bytes outside explicit edit spans. Reject ambiguous ownership. | Add unknown fields, comments, unusual whitespace, and reordered records. A no-op must preserve all bytes. One move must change only the declared pose spans. Any unrelated loss falsifies the contract. |
| 2 | **Operation-count search budgets** | Stop after a fixed number of expansions or improvement steps. Use stable queue ties. Keep wall-clock cancellation separate from the result. | Repeat the same input on one and many cores under idle and heavy load. Compare canonical results at the same operation budget. Any unexplained difference fails. |
| 3 | **Conservative spatial broad-phase filtering** | Use a spatial index only to remove impossible obstacle candidates. Keep one authoritative narrow-phase geometry check. | Compare indexed candidates with a brute-force scan on generated shapes at cell borders and exact clearances. One missed collision fails. Measure candidate counts separately from elapsed time. |
| 4 | **Nearest-target distance fields for multi-terminal routing** | Build a stable lower-bound distance field. Keep the exact route cost and obstacle checks outside the estimate. | Compare with Dijkstra on small generated multilayer grids. Any route with a larger cost than the exact optimum, when search completes, fails. Distinguish equal-cost alternative paths from errors. |
| 5 | **Relaxed reachability before expensive routing** | Remove selected routing constraints only for an impossibility screen. A disconnected relaxed graph permits early refusal. Connectivity does not imply a legal route. | Exhaustively enumerate small grids. If the screen says impossible where the full legal router finds a path, it fails. Include via spans, planes, and blocked pad exits. |
| 6 | **Dependency-tracked incremental DRC** | Cache a result only for a declared geometry-and-rule dependency set. Recheck the affected region after an edit. | After each generated edit, compare the full multiset of incremental findings with a fresh full check, with report caps disabled. One missing or stale finding fails. Include rule-only and library-only changes. |
| 7 | **Semantic downgrade with a loss report** | Classify each feature as exact, changed in appearance, approximated, or blocked. Write a separate staged copy only after consent. | Use generated projects with one feature per case. Open and resave the output in the target version. Any undeclared semantic change, overwritten original, or mixed failed output fails. |
| 8 | **Hierarchy closure before export or annotation** | Resolve the root and every sheet instance. Bind netlist, BOM, and board update to the same complete instance set. Refuse missing children. | Rename a child, use a repeated sheet, vary path case, and remove one file. The result must include every declared instance or fail. A success status with a missing component fails. |
| 9 | **BOM identity and pooled-demand ledger** | Keep manufacturer, MPN, supplier assignment, population, and board count explicit. Sum demand across all lines for each stock identity. | Use three lines that each need five units from stock of twelve. It must report demand fifteen and shortage three. Then change one manufacturer or supplier identity; incorrect merging fails. |
| 10 | **Derived-scene isolation with revision-bound selection** | Keep rendering, picking, and review overlays outside the design model. Tag each derived scene and pick result with its source revision. | Delay a render while the document changes. An old pick must be rejected or resolved again. Switching GPU backends must not change saved design bytes. A stale pick that edits another item fails. |

These ideas have different evidence and cost. The upstream nearest-target report compares path cost on **1,700 random boards** but allows equal-cost route differences. The relaxed-flood report explains that it removes the sharp-turn constraint for the screen. These facts support the separation of a heuristic from the authoritative check; they do not validate a new implementation. [39][40]

For incremental DRC, the strongest acceptance test is equality with an uncapped full result, not equality with a truncated UI list. Blood's reference comparison explicitly leaves some above-cap findings open. For downgrade, compare electrical meaning and declared loss, not only whether a file opens. For hierarchy, make incomplete success impossible by contract. [33][30][19]

Use generated, independently authored test inputs. Keep the generator specification public. Record input count, rejected cases, timeouts, unsupported features, seeds, machine configuration, tool versions, and expected invariants. Count an unsupported input as unsupported, not as a pass.

## Synthesis

**Adopt narrow, testable interfaces. Do not adopt a broad “production-ready” conclusion from the current evidence.** Three dimensions drive the decision.

| Dimension | What the evidence supports | What it does not support | Recommended condition |
|---|---|---|---|
| Functional scope | Broad local editing, review, simulation, libraries, and 3D integration | Equal maturity for every engine and platform | Select one engine, platform, and file-format baseline for each workflow |
| Correctness | Differential tests, defect reports, model-level proofs, explicit limits | Complete physical correctness or uncapped DRC equivalence | Require independent readback, full checks, and declared unsupported states |
| Reproducibility | Exact review bases, branch tips, some release source pins, public harness paths | Complete replay of private designs or identical results across all hardware | Freeze binaries, dependencies, libraries, fonts, settings, and test input identities |
| Reuse | MIT original code in parts of the system and explicit component notices | One permissive license for the combined product or its assets | Complete the component and asset rights audit before distribution |

**For current production designs:** retain regular KiCad. Check manufacturing outputs independently. Blood's own release says to keep it installed. If 18.1 was used with affected child-sheet paths, regenerate BOM and netlist outputs. Review prior footprint removals. Do not rely on a zero exit code without checking hierarchy warnings. [19][19][19]

**For adopting Backplane main:** pin `6db0f2fb6b1dc8a0e64dec6134deab43c5495162` if this exact snapshot is required. Record the separate Blood pin and runtime version. The 29 December preflight merge is on that main history, but the named stable and nightly releases predate it. A main-source correction does not repair an installed older binary. [2][43][26][27]

**For a deterministic local EDA tool:** start with lossless edits, explicit hierarchy closure, fixed work budgets, and full-result differential tests. Add acceleration only behind the same semantic contract. Keep renderer state outside the design. Accept no AI proposal as a placement, routing, pour, or DRC authority. Require a validated proposal, a deterministic check, and a user-controlled commit boundary. Backplane's existing batch behavior shows why the last boundary must be stated precisely. [4][14][14]

**Missing evidence remains material.** The organization inventory and six baseline comparisons are resolved. The complete changed-file sets are not. All external forks are not audited. Enterprise and bundled-component licenses are not complete at crate and binary level. Private test boards and some platform checks prevent full public reproduction. There is no independent certification of the reported EDA correctness or speed. Use this report as a versioned technical screen, not as production sign-off or legal clearance. [32][8][30][7]

## References

1. *BackplaneWorks repositories · GitHub*. https://github.com/orgs/BackplaneWorks/repositories?type=all
2. *api.github.com*. https://api.github.com/repos/BackplaneWorks/Backplane/commits/main
3. *api.github.com*. https://api.github.com/repos/BackplaneWorks/.github/commits/main
4. *kicad-blood/docs/ARCHITECTURE.md at main · BackplaneWorks/kicad-blood · GitHub*. https://github.com/BackplaneWorks/kicad-blood/blob/main/docs/ARCHITECTURE.md
5. *Backplane_KiCad_Library/LICENSES.md at main · BackplaneWorks/Backplane_KiCad_Library · GitHub*. https://github.com/BackplaneWorks/Backplane_KiCad_Library/blob/main/LICENSES.md
6. *kistack/LICENSE at main · BackplaneWorks/kistack · GitHub*. https://github.com/BackplaneWorks/kistack/blob/main/LICENSE
7. *kicad-blood/LICENSE.README at main · BackplaneWorks/kicad-blood · GitHub*. https://github.com/BackplaneWorks/kicad-blood/blob/main/LICENSE.README
8. *BackplaneWorks/Backplane/formal/lean-eda/README.md*. https://github.com/BackplaneWorks/Backplane/blob/main/formal/lean-eda/README.md
9. *BackplaneWorks/Backplane/docs/kicad-route-bench.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/kicad-route-bench.md
10. *perf(placement): make contact sites outward and skip covered runs (9x at 300 parts, same result) by i2cjak · Pull Request #2830 · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/pull/2830
11. *perf(kicad): the router straightens a found way 15 times sooner by i2cjak · Pull Request #2957 · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/pull/2957
12. *BackplaneWorks/Backplane/docs/CERTIFIED_GERBER_NETLIST_BENCHMARK.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/CERTIFIED_GERBER_NETLIST_BENCHMARK.md
13. *BackplaneWorks/Backplane/docs/kicad-sim-bench.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/kicad-sim-bench.md
14. *BackplaneWorks/Backplane/docs/kicad-edit.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/kicad-edit.md
15. *api.github.com*. https://api.github.com/repos/BackplaneWorks/Backplane/commits/d1f9e8fa96d475714da1d226cdae3aee079b8a60
16. *Release Backplane KiCad 10.99.0-bp.17.3 · BackplaneWorks/Backplane_KiCad*. https://github.com/BackplaneWorks/Backplane_KiCad/releases/tag/backplane-kicad-v10.99.0-bp.17.3
17. *BackplaneWorks/Backplane/deploy/kistack.lock*. https://github.com/BackplaneWorks/Backplane/blob/main/deploy/kistack.lock
18. *BackplaneWorks/Backplane/deploy/kicad-library.lock.json*. https://github.com/BackplaneWorks/Backplane/blob/main/deploy/kicad-library.lock.json
19. *Release KiCad Blood 10.99.0-bp.18.2 (Experimental) · BackplaneWorks/kicad-blood · GitHub*. https://github.com/BackplaneWorks/kicad-blood/releases/tag/backplane-kicad-v10.99.0-bp.18.2
20. *Backplane Kicad*. https://api.github.com/repos/BackplaneWorks/Backplane_KiCad/compare/516c414667ec7543190cbdde800dfd4179c9576f...main
21. *Backplane Enterprise*. https://api.github.com/repos/BackplaneWorks/Backplane_Enterprise/compare/42a447dcf5bb92db05a061c22272f6735e354ab1...main
22. *Backplane Kicad Library*. https://api.github.com/repos/BackplaneWorks/Backplane_KiCad_Library/compare/80e296356dcde21e5453b44bb4ea7aac811c0295...main
23. *api.github.com*. https://api.github.com/repos/BackplaneWorks/kistack/compare/58081a5bdfb6513918524bbd16a42a7d13b6b1ca...main
24. *GitHub - BackplaneWorks/Backplane_Enterprise: Open-source (MIT), self-hostable and AWS-managed enterprise control plane for Backplane hardware & firmware teams · GitHub*. https://github.com/BackplaneWorks/Backplane_Enterprise
25. *BackplaneWorks/Backplane_KiCad/LICENSE.README*. https://github.com/BackplaneWorks/Backplane_KiCad/blob/main/LICENSE.README
26. *Release Backplane 0.17.3 · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/releases/tag/v0.17.3
27. *Release v0.17.4-nightly.20261226.1 · BackplaneWorks/Backplane*. https://github.com/BackplaneWorks/Backplane/releases/tag/v0.17.4-nightly.20261226.1
28. *Release KiCad Blood 10.99.0-bp.18.1 (Experimental) · BackplaneWorks/kicad-blood · GitHub*. https://github.com/BackplaneWorks/kicad-blood/releases/tag/backplane-kicad-v10.99.0-bp.18.1
29. *Kicad Blood*. https://api.github.com/repos/BackplaneWorks/kicad-blood/commits/main
30. *Export project for KiCad 10, and GerbView in the built-in KiCad editor · BackplaneWorks/Backplane#3264*. https://github.com/BackplaneWorks/Backplane/pull/3264
31. *KiCad preflight can miss a net-tie bypass, a cut trace and a parts shortage · BackplaneWorks/Backplane#3259*. https://github.com/BackplaneWorks/Backplane/issues/3259
32. *10.99.0-bp.17.3 on Windows: zone refill creates two cross-net copper overlaps and six clearance violations near teardrops · BackplaneWorks/Backplane_KiCad#56*. https://github.com/BackplaneWorks/Backplane_KiCad/issues/56
33. *kicad-blood/PARITY_MATRIX.md at main · BackplaneWorks/kicad-blood · GitHub*. https://github.com/BackplaneWorks/kicad-blood/blob/main/PARITY_MATRIX.md
34. *Backplane/docs/kicad-ipc.md at main · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/kicad-ipc.md
35. *BackplaneWorks/Backplane/docs/design-review.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/design-review.md
36. *BackplaneWorks/Backplane/docs/kicad-sim.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/kicad-sim.md
37. *BackplaneWorks/Backplane/native/gpui/Cargo.toml*. https://github.com/BackplaneWorks/Backplane/blob/main/native/gpui/Cargo.toml
38. *BackplaneWorks/Backplane/native/host/Cargo.toml*. https://github.com/BackplaneWorks/Backplane/blob/main/native/host/Cargo.toml
39. *perf(host): the board router heads for the nearest pad instead of flooding a net's box by i2cjak · Pull Request #2837 · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/pull/2837
40. *perf(kicad): the router says at once when a net has no way by i2cjak · Pull Request #2954 · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/pull/2954
41. *api.github.com*. https://api.github.com/repos/BackplaneWorks/Backplane/compare/0abb90ee520ee911c5fe65c9c21f9053920980e1...main
42. *Kicad Blood*. https://api.github.com/repos/BackplaneWorks/kicad-blood/compare/6f6ee3b4562f21e2ffcaa7175d22b6e5a9e38fd0...main
43. *api.github.com*. https://api.github.com/repos/BackplaneWorks/Backplane/pulls/3295
44. *Fix KiCad preflight net-tie bypass, non-plated drill cuts, and pooled BOM shortages · BackplaneWorks/Backplane#3295*. https://github.com/BackplaneWorks/Backplane/pull/3295
45. *GitHub - BackplaneWorks/Backplane: Agentic hardware development with KiCad, written in Rust · GitHub*. https://github.com/BackplaneWorks/Backplane
46. *api.github.com*. https://api.github.com/orgs/BackplaneWorks/repos?per_page=100&type=all
47. *Backplane/AGENTS.md at main · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/blob/main/AGENTS.md
48. *BackplaneWorks/Backplane/native/host/crates/bp-placement/Cargo.toml*. https://github.com/BackplaneWorks/Backplane/blob/main/native/host/crates/bp-placement/Cargo.toml
49. *BackplaneWorks/Backplane/native/host/crates/bp-prof/Cargo.toml*. https://github.com/BackplaneWorks/Backplane/blob/main/native/host/crates/bp-prof/Cargo.toml
50. *BackplaneWorks/Backplane/native/wasm-core/Cargo.toml*. https://github.com/BackplaneWorks/Backplane/blob/main/native/wasm-core/Cargo.toml
51. *BackplaneWorks/Backplane/test/files/kipc-probe/Cargo.toml*. https://github.com/BackplaneWorks/Backplane/blob/main/test/files/kipc-probe/Cargo.toml
52. *BackplaneWorks/Backplane_KiCad/BACKPLANE_IPC.md*. https://github.com/BackplaneWorks/Backplane_KiCad/blob/main/BACKPLANE_IPC.md
53. *BackplaneWorks/Backplane/docs/floorplanner.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/floorplanner.md
54. *BackplaneWorks/Backplane/deploy/licenses/step2glb/NOTICE.md*. https://github.com/BackplaneWorks/Backplane/blob/main/deploy/licenses/step2glb/NOTICE.md
