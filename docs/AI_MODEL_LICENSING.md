# HyperRoute Local AI Model Licensing

> **Core Principle:** HyperRoute’s PCB router, DRC and board-audit engine, solvers, desktop GUI, and KiCad plugin are **100% free and open source (`GNU AGPL-3.0-or-later`)** forever. You can also run **any open-weight model you bring yourself (BYOM)** or our **free prior-round Community Lite (`1.7B` or `4B`) model** with **no license key and no account**. Paid licenses apply **only** to current-round commercial **HyperRoute Local AI Model Packs (`.hrpack`)**, validated **100% offline** via Ed25519-signed license files (`.hrlic`) with **JetBrains-style annual perpetual fallback**.

---

## 1. What Is Free vs. What Is Licensed

HyperRoute keeps a strict, permanent boundary between **open-source software** and **domain-trained model weights** (standalone `.hrpack` data bundles loaded dynamically at runtime):

| Component | License | Key Required | Network Required |
|---|---|---|---|
| **HyperRoute Core Engine** (router, placer, KiCad 10 DRC/audit, thermal/SI/EM/SPICE solvers, 2D/3D/exploded viewer, CLI, GUI, KiCad IPC plugin, MCP server) | `GNU AGPL-3.0-or-later` | Never | Never |
| **BYOM (Bring Your Own Model)** — any unmodified GGUF, Apple Silicon MLX, or ONNX weights you supply (such as stock Qwen3, Llama, or Mistral) | Upstream model license | Never | Never |
| **HyperRoute Community Lite (`1.7B` or `4B`, prior round)** — compact domain-tuned model for hobbyists, students, and open hardware | Community Free (`community_free`) | Never | Never |
| **Commercial HyperRoute Model Packs (`.hrpack`)** — current-round `Lite (4B)`, `Fast (8B)`, `Pro (14B)`, `MoE (30B-A3B)`, `Workstation (32B)`, and future `VLM` / specialist packs in GGUF and Apple Silicon MLX | HyperRoute Commercial Model License (with Apache-2.0 base attributions preserved) | Yes (`.hrlic` or `HRLIC1-...`) | Download only; zero network at runtime |

Opening, editing, placing, routing, auditing, simulating, or exporting any KiCad board **never** requires a license key, even if a commercial model license is absent or expired.

---

## 2. Licensing Tiers and Indicative Pricing

All inference runs **100% locally on your own GPU or Apple Silicon Mac** — flat pricing, zero per-token metering, zero cloud uploads, and zero board IP leaving your machine.

| Tier | Intended Buyers | Indicative Price (USD / GBP) | Included `.hrpack` Models and Formats | Seats and Rights |
|---|---|---|---|---|
| **Community / Open Hardware** | Hobbyists, students, KiCad OSS makers | **$0** | Unrestricted **BYOM** plus free prior-round **Community Lite (`1.7B`/`4B`)** | Unlimited personal and open-hardware use; no key required |
| **Indie / Solo Engineer** | Freelance EE consultants, solo founders (<$250k revenue) | **$29/mo** or **$290/yr** *(~£23/mo or £230/yr)* | Commercial **Lite (`4B`) + Fast (`8B`) + Pro (`14B`)** (GGUF and Apple Silicon MLX) | 1 named engineer (up to 3 personal machines); **annual perpetual fallback** |
| **Pro Engineer** | Commercial hardware startups and SME engineering teams | **$69/mo** or **$690/yr** *(~£55/mo or £550/yr)* | All Indie packs plus **MoE (`30B-A3B`) + `32B` Workstation + VLM** packs, priority Round N releases, and dataset provenance dossier | 1 commercial seat; **annual perpetual fallback** |
| **Team / Hardware Lab** | 5–25 seat hardware engineering teams | **$55/seat/mo** or **$550/seat/yr** *(min 5 seats: $2,750/yr)* | Everything in Pro plus **LAN shared `.hrpack` mirror** and centralized offline compliance export (`JSON`/`CSV`) | Multi-seat org `.hrlic` (`seats: N`); **annual perpetual fallback** |
| **Enterprise / Air-Gapped** | Defence, aerospace, automotive, medical, >25 seats | **$10,000–$35,000+/yr** (custom) | Air-gapped offline bundle delivery (USB/S3 mirror), private house-rules LoRA fine-tuning, signed SBOM and provenance dossier, SLA | Air-gapped org `.hrlic` (`air_gapped: true`); **annual perpetual fallback** |

### Opt-In Remote Cloud AI API Tiers (No Local GPU Required)

HyperRoute stays **100% local-only and air-gapped by default** (`0` network calls, zero silent fallback). For engineers on thin laptops or integrated graphics without enough local VRAM, HyperRoute offers an explicitly opt-in, zero-data-retention HTTPS API hosted on **Google Cloud Run GPU** (`RTX PRO 6000 Blackwell 96 GB` and `L4`, UK/EU and US regional residency, Plan Item `1123`):

| Cloud Plan | Target User | Price (USD / GBP) | Monthly Allowance | Models & Privacy |
|---|---|---|---|---|
| **Cloud Starter** | Hobbyists & solo engineers on thin laptops / 8 GB Macs | **$19/mo** or **$190/yr** *(~£15/mo or £150/yr)* | **10M weighted tokens** (hard cap; `$5 / 5M` optional top-up) | `Lite 4B`, `Fast 8B`, `Pro 14B`; Zero Data Retention |
| **Cloud Pro** | Commercial engineers without a 24–48 GB workstation GPU | **$49/mo** or **$490/yr** *(~£39/mo or £390/yr)* | **35M weighted tokens** + 80% prompt-cache discount | All Starter + **`MoE 30B-A3B`**, **`32B Workstation`**, future **`VLM`**; priority warm pool; Zero Data Retention |
| **Local + Cloud Hybrid** | Existing Local `.hrlic` owners travelling on laptops | **+$25/mo** *(5M burst included in Annual Local Pro)* | **20M burst tokens/mo** | Matches Local `.hrlic` tier; returns to 100% air-gapped local automatically |
| **Cloud Team** | 5–25 seat hardware teams without local GPU workstations | **$39/seat/mo** or **$390/seat/yr** (min 5 seats) | **40M pooled tokens / seat** | All models, org API keys, per-seat spend caps, UK/EU or US regional pinning |
| **Pay-As-You-Go API** | CI/CD automation, MCP agents, batch DRC reviewers | **Metered per 1M tokens** (`$10` prepaid minimum) | Configurable monthly spend cap | `4B`: `$0.25/$0.50` · `8B`: `$0.40/$1.00` · `30B-A3B`: `$0.60/$1.60` · `14B`: `$0.75/$1.80` · `32B`: `$1.20/$3.00` (in/out) |

---

## 3. Annual Perpetual Fallback vs. Monthly Plans

Hardware projects span years and often need deterministic reproduction long after a contract closes. Under **JetBrains-style annual perpetual fallback**, your paid model rounds **never stop working** if you choose not to renew.

![Annual Perpetual Fallback timeline showing permanent offline authorization for model rounds released on or before updates_until_utc](images/ai-licensing/perpetual-fallback-timeline.svg)

### Annual Plan (`perpetual_fallback: true`)
- Every commercial `.hrpack` manifest carries a cryptographically signed **`release_utc`** timestamp recording the release date of that model round.
- Your annual `.hrlic` carries **`updates_until_utc`** (12 months from purchase or renewal) and **`expires_utc: null`**.
- **Deterministic rule:** Any pack whose `release_utc <= license.updates_until_utc` is authorized **permanently**.
- **Clock-independent:** Perpetual fallback validation does **not** read your computer’s wall clock. It is immune to clock skew and stays valid a decade from now inside an air-gapped lab.
- Renewing your annual plan issues an updated `.hrlic` with a new `updates_until_utc`, immediately unlocking newer model rounds.

### Optional Monthly Plan (`perpetual_fallback: false`)
- Monthly plans suit short projects or evaluation and carry a rolling **`expires_utc`** date updated on each billing cycle.
- Includes a **14-day offline grace window** past `expires_utc`: commercial packs continue running with a non-blocking renewal banner so an in-progress board release is never interrupted.
- After the 14-day grace window ends, commercial `.hrpack` loading pauses and HyperRoute offers a one-click switch to **Community Lite** or **BYOM** while all core EDA features keep working.

---

## 4. Offline Cryptographic Validation Architecture

HyperRoute builds directly on its existing Ed25519-signed **`HRPK0001`** bundle format (`include/kr/ai_hrpack_bundle.hpp`) and adds a dedicated, zero-network entitlement module (**`kr::ai_license`**, Plan Item `1119`), with a planned CNSA 2.0-ready **Hybrid Post-Quantum (`Ed25519 + ML-DSA-65` NIST FIPS 204)** upgrade (Plan Item `1120`) requiring both classical and post-quantum signatures to verify (`AND` semantics).

![Offline two-key Ed25519 validation flow separating model signing keys from license signing keys with zero runtime network calls](images/ai-licensing/offline-ed25519-validation.svg)

### Security and Privacy Properties
1. **Zero runtime network calls (`network_calls: 0`):** HyperRoute never phones home, never sends telemetry, and never requires internet access to validate a license or run inference.
2. **Two-key cryptographic separation:** The **Model Signing Keyring (`hr-pack-*`)** and the **License Signing Keyring (`hr-lic-*`)** are strictly separate Ed25519 keypairs pinned in HyperRoute. Rotating or revoking one never invalidates the other.
3. **Strict canonical parsing:** `.hrlic` files are parsed via `StrictJsonParser` — fail-closed on duplicate JSON keys, trailing bytes, malformed UTC timestamps, invalid hex signatures, or unknown schema versions.
4. **Offline revocation list:** Fraudulent or refunded licenses can be listed in a tiny signed offline Certificate Revocation List (`revoked_license_ids`) bundled with future HyperRoute or `.hrpack` releases and checked locally with zero phone-home.
5. **Human-auditable `.hrlic` format:** Security teams can inspect every field before deploying a license file:

```json
{
  "schema_version": 1,
  "license_id": "lic_01JXYZ89ABCDEF",
  "key_id": "hr-lic-2027-ed25519-v1",
  "customer": {
    "org": "Acme Hardware Ltd",
    "email_sha256": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
  },
  "tier": "pro",
  "allowed_pack_tiers": ["community_free", "indie", "pro"],
  "allowed_formats": ["GGUF", "MLX", "ONNX"],
  "seats": 1,
  "issued_utc": "2027-01-15T00:00:00Z",
  "updates_until_utc": "2028-01-15T00:00:00Z",
  "expires_utc": null,
  "perpetual_fallback": true,
  "air_gapped": true,
  "signature_ed25519_hex": "<128 lowercase hex chars signing canonical JSON without signature>"
}
```

For quick copy-and-paste in the desktop GUI or CLI, the exact same signed JSON can also be encoded as a single-line compact token: **`HRLIC1-<base64url>`**.

---

## 5. User, CLI, GUI, and IT Deployment Workflows

### Individual Engineer (Desktop GUI)
1. Purchase Indie or Pro in the HyperRoute portal; receive your `.hrlic` file (plus pasteable `HRLIC1-...` key) and authenticated download links for your `.hrpack` model files (`GGUF` for Windows/Linux/CUDA/ROCm/CPU, `MLX` for Apple Silicon Macs).
2. Open **Settings -> Local AI & License** in HyperRoute.
3. Click **Import `.hrlic` File** or paste your **`HRLIC1-...`** key. HyperRoute verifies the Ed25519 signature offline and writes the file atomically (`0600` permissions) to your user config directory (`%APPDATA%\HyperRoute\license.hrlic` on Windows; `~/.config/hyperroute/license.hrlic` on macOS and Linux).
4. Sideload or select your `.hrpack` bundle. The status badge displays **FOSS Core (`AGPL-3.0`) + Licensed Tier + Perpetual Fallback Cutoff Date + `Network calls: 0`**.

### Command Line (`hyperroute` CLI)
```bash
# Install and cryptographically verify a license file or HRLIC1 token (atomic 0600 write; preserves prior file on error)
hyperroute --install-license /path/to/license.hrlic
hyperroute --install-license "HRLIC1-eyJzY2hlbWFfdmVyc2lvbiI6MS..."

# Check active license status or point to a specific path (or use HYPERROUTE_LICENSE_FILE)
hyperroute --license-file /etc/hyperroute/license.hrlic --license-status
```

`--license-status` prints deterministic, machine-readable JSON for software asset management and compliance audits:

```json
{
  "status": "valid",
  "tier": "pro",
  "org": "Acme Hardware Ltd",
  "perpetual_fallback": true,
  "updates_until_utc": "2028-01-15T00:00:00Z",
  "expires_utc": null,
  "allowed_pack_tiers": ["community_free", "indie", "pro"],
  "allowed_formats": ["GGUF", "MLX", "ONNX"],
  "air_gapped": true,
  "network_calls": 0,
  "foss_core_unencumbered": true,
  "byom_allowed": true,
  "community_lite_allowed": true
}
```

### Team and Enterprise IT Deployment (MDM and Air-Gapped Labs)
- **Zero activation servers:** IT deploys the org `.hrlic` via MDM, Ansible, or Group Policy to `/etc/hyperroute/license.hrlic` (Linux/macOS) or `%ProgramData%\HyperRoute\license.hrlic` (Windows).
- **Internal LAN `.hrpack` mirror:** Teams download each Round N `.hrpack` once and serve it on an internal file share or LAN mirror (`tools/hrpack_registry.py`); engineers sideload offline with zero external internet access.
- **Per-org provenance metadata:** Team and Enterprise `.hrpack` downloads stamp signed provenance metadata (`org_id` / `license_id`) for internal audit traceability.

---

## 6. Legal and IP Compliance Guarantees

- **Clean `Apache-2.0` Base-Model Chain:** Commercial Round 6+ packs fine-tuned from `Apache-2.0` base models (such as `Qwen3`) are distributed under **Apache-2.0 Section 4**, which permits commercial licensing of derivative weights while retaining upstream notices. Every commercial `.hrpack` bundles verbatim `LICENSE.Apache-2.0` and a `NOTICE` file documenting HyperRoute’s fine-tuning and quantization modifications.
- **Verified Permissive Training-Data Ledger:** HyperRoute’s training pipeline enforces a fail-closed SHA-256 dataset gate restricted strictly to permissive licenses (`MIT`, `Apache-2.0`, `BSD-3-Clause`), with `sealed_panel_opened = false` and **zero customer board data collected or trained on**.
- **Pure `AGPL-3.0` Software Freedom:** Commercial weights are never compiled into or linked with the HyperRoute binary, and HyperRoute never restricts users from running modified open-source builds or bringing their own open-weight models.

> **Pre-launch note:** Before commercial checkout opens, formal Commercial Model EULA terms (seat definitions, redistribution prohibitions, liability limits, and global VAT/sales-tax handling via Merchant of Record) will be finalized with an IP/open-source solicitor.

---

## 7. Frequently Asked Questions

**Can I use HyperRoute in a completely air-gapped defence or aerospace lab?**
Yes. Neither HyperRoute nor `kr::ai_license` makes any runtime network call. Transfer `.hrpack` files and your `.hrlic` certificate across your approved media boundary once, verify their SHA-256 and Ed25519 signatures locally, and run completely offline forever.

**What happens if I cancel my annual subscription after one year?**
Every model round released on or before your `updates_until_utc` date stays permanently licensed offline. You only need to renew if you want newer model rounds released after that date.

**Do I need a license key to route boards, run KiCad DRC/audit, or use my own local GGUF/MLX model?**
Never. All core HyperRoute EDA features, BYOM open-weight models, and the free prior-round Community Lite (`1.7B`/`4B`) model run with zero license key.

**Why not use obfuscation or always-online DRM?**
HyperRoute is open source (`AGPL-3.0`) and designed for privacy-first, air-gapped hardware engineering. Always-online DRM would break air-gapped labs and contradict HyperRoute’s core promise. Hardware teams pay for clean commercial licensing, auditable IP provenance, authenticated portal access to current-round domain models, and ongoing Round N accuracy improvements.

**Can an Indie engineer use one license on both a Windows workstation and an Apple Silicon MacBook Pro?**
Yes. An Indie license covers 1 named engineer across up to 3 personal machines and includes both GGUF (Windows/Linux/CUDA/ROCm/CPU) and Apple Silicon MLX quantizations.
