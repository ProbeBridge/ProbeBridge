# HBView Agent Capture Control Wrapper - 2026-06-19

## Base

- ProbeBridge branch: `main`
- Scope: host-side control wrapper and product memory-policy documentation.
- Firmware, PRLE encoder, USB endpoint policy, BitScrambler, and HBView binary
  were not changed in this patch.

## Goal

Make an agent-friendly path for:

1. running the product LA capture CLI,
2. producing the standard `hb_la_product_summary` JSON/artifacts,
3. asking HBView to open the preferred `.dsl`/`.sr` artifact through the local
   HBView JSON-RPC socket.

This is a control-plane integration only. It intentionally does not stream
waveform samples through JSON/RPC.

## Files Changed

- `skill/hbview_agent_capture.py`
- `docs/hb_probe_node_product_spec.md`
- `report/hbview_agent_capture_control_wrapper_20260619.md`

## Implementation

Added:

```bash
skill/hbview_agent_capture.py
```

Default flow:

```text
hbview_agent_capture.py
-> hbprobe_bulk.py la-product-capture --summary-json capture/hb_agent_la_<rate>k_<timestamp>.json
-> HBView tools/hbview_rpc.py open-summary <summary.json>
```

Important options:

- `--sample-rate` / `--sample-rate-hz`
- `--seconds`
- `--active-channels`
- `--target-bytes`
- `--product-storage-bytes`
- `--trigger`
- `--pre-samples`
- `--post-samples`
- `--pair-policy`
- `--raw-pairs`
- `--skip-hbview-open`
- `--allow-open-fail`
- `--dry-run`

Unknown extra options can be forwarded after `--`.

The script prints a compact result from the summary:

```text
hbview-agent-result: summary=... class=... mode=... action=... artifact=...
```

## Fragmentation Policy

Updated `docs/hb_probe_node_product_spec.md` with a realtime waveform transfer
memory policy:

- fixed-size PRLE/raw blocks,
- preallocated block pools and USB/GUI buffers,
- explicit block ownership states,
- sequence headers for reorder/loss detection,
- batched GUI append/update,
- RPC/MCP/HBView local socket used only for control-plane commands.

Future realtime HBView display should use fixed reusable slabs or bounded
shared-memory/ring slots. Waveform payloads should not be sent as JSON messages.

## Validation

Python syntax:

```bash
python3 -m py_compile skill/hbview_agent_capture.py
```

Result: pass.

Dry run:

```bash
python3 skill/hbview_agent_capture.py \
  --dry-run \
  --sample-rate 40000000 \
  --seconds 0.05 \
  --trigger pc \
  --pre-samples 1000 \
  --post-samples 2000 \
  --quiet \
  -- --max-error-pct 10
```

Result: pass. It printed the expected `la-product-capture` command and HBView
`open-summary` command without accessing hardware.

## Next Step

Use this wrapper as the agent-facing entry point for capture-and-open workflows.
The next HBView-side step is still GUI integration: call the same product
capture contract from UI actions and load the summary/artifact through the
existing loader path.
