---
name: cube-agentic-ai-routing
description: Use this skill for STM32, STM32Cube, or STM32 AI requests to select the applicable connector capabilities before planning or executing work.
license: see LICENSE.md
---

# STM32 Routing (generated)

## Offer scope

This agentic-AI offer currently supports only HAL2-compatible STM32 series, such as STM32C5, operated with STM32CubeMX2.

It does not cover STM32 series operated with the classic HAL and STM32CubeMX: STM32N6, STM32H7, STM32H5, STM32F7, STM32F4, STM32F2, STM32C0, STM32G0, STM32F1, STM32F0, STM32G4, STM32F3, STM32U5, STM32U3, STM32U0, STM32L5, STM32L4+, STM32L4, STM32L0, STM32WBA, STM32WB, STM32WB0, STM32WL

Use this routing catalog to select the applicable connector skill and MCP server for the current STM32 workflow phase.
Do not invent service priority. Propose another service only as allowed by this file.

## cube-agentic-ai-build@1.0.0

### build.environment-setup

- Phase description: Manage STM32Cube environment set-up for build
- Use this artifact: skill://cube-agentic-ai-cli-build-environment-setup
- Example invocation: "Check environment setup for STM32Cube build."

### build.build-launch

- Phase description: Manage STM32Cube build launch.
- Use this artifact: skill://cube-agentic-ai-cli-build-launch
- Preconditions: build environment setup has been checked.
- Example invocation: "Launch STM32Cube build on my project."

## cube-agentic-ai-programmer@1.0.0

### cubeprog.flash-program
- Phase description: Program a firmware image to an STM32 target — to internal flash or to external flash through an `.stldr` flash loader — on both TrustZone-enabled and non-TrustZone devices.
- Use this artifact: mcp://cubeprog, skill://cube-agentic-ai-prg-flash-program
- Preconditions: **No debug session is active** (a DAP/GDB session owns the ST-LINK exclusively — reload the image through the debugger instead); the user's request authorizes flashing an image already flashed or approved in this chat (same path and SHA-256) with no extra approval, repeats included; a new or changed image (e.g. after a rebuild) needs one blocking approval naming its path and SHA-256 (a yes given once before a change → regeneration → build sequence covers the image that sequence produces, so the user can approve before leaving; without it, the turn ends with the blocking approval and a pending-decision first line) — no digest is required from the user; the build that produced the image did not fail (assumed unless the conversation shows otherwise — never asked); a target is connected over SWD/JTAG (or bootloader interface); the firmware file path is accessible and uses a supported format — `.bin`/`.binary`, `.hex`, `.srec`/`.s19`, `.elf`/`.out`/`.axf`, plus an `.stldr` loader for external flash. A raw `.bin` without an explicit address falls back to the start address detected for the device family.
- Verification hint: Programming always verifies the image. The internal-flash tool does not reset or start by default; it starts the application only when `reset=run` or `reset=auto` is explicitly requested. Summarize the target and verification outcome without pasting raw CLI output.
- Example invocation: "Program app.hex to the connected STM32H7 over SWD."

### cubeprog.device-inspect
- Phase description: Discover connected STM32 probes/devices and read memory content.
- Use this artifact: mcp://cubeprog, skill://cube-agentic-ai-prg-device-inspect
- Coverage: probe enumeration (ST-LINK serials, USB DFU targets), 32-bit word reads from any memory address, resolved STM32CubeProgrammer CLI path and version
- Preconditions: At least one target/probe is connected.
- Example invocation: "List all connected STM32 boards and read 16 words at 0x08000100."

### cubeprog.erase
- Phase description: Erase STM32 flash — full-chip mass erase or specific sectors.
- Use this artifact: mcp://cubeprog, skill://cube-agentic-ai-prg-erase
- Coverage: full mass erase (default) and sector-range erase
- Preconditions: Target connected and no active debug session; device not locked at a protection level that blocks erase.
- Example invocation: "Mass-erase the connected STM32L4 before reflashing."

### cubeprog.option-bytes
- Phase description: Read, write, and enumerate STM32 option bytes (RDP, TrustZone, watchdog, boot, etc.).
- Use this artifact: mcp://cubeprog, skill://cube-agentic-ai-prg-option-bytes
- Coverage: live option-byte values, per-field write (`NAME=value`), and device-defined option-byte catalog
- Preconditions: Target connected; understand that some option-byte changes trigger a reset or are irreversible.
- Example invocation: "Show current option bytes, then set nBOOT0=1."

### cubeprog.security-lock
- Phase description: Lock STM32 devices via RDP regression with password (OEM1/OEM2).
- Use this artifact: mcp://cubeprog, skill://cube-agentic-ai-prg-security-lock
- Coverage: RDP level 1 lock (`-lockRDP1`, OEM1) and RDP level 2 lock (`-lockRDP2`, OEM2); reports whether the connected device supports RDP regression with password when no password is given
- Preconditions: Target(s) connected. A bare `port=SWD` locks every connected board; provide the password words (a single word is repeated to the count the device needs).
- Verification hint: Summarize the result for each board, including clear per-board errors for unsupported silicon.
- Example invocation: "Lock all connected boards at RDP level 1 with password 0x12345678."

### cubeprog.docs
- Phase description: Search the local STM32CubeProgrammer knowledge base for CLI usage, interfaces, troubleshooting and security guidance.
- Use this artifact: mcp://cubeprog, skill://cube-agentic-ai-prg-docs-knowledge
- Coverage: overview, CLI reference, connection interfaces, programming guide (starting the application after programming with a separate, explicitly requested `--start` command; requests that cannot be executed as stated — a generic check comparing the request's expected effect and target board with what each operation actually does, independent of wording or language; MCP tools behaviour reference with the parameters, defaults and results of every tool), troubleshooting (including `DEV_CONNECT_ERR` caused by a probe held by an active debug/GDB session, the connection guard, and firmware that only starts after an unplug/replug due to the latched flash-empty boot state), security features (option-byte tools, `lock_chip` multi-board behaviour, RDP/OEM keys, high-risk option bytes), scope and supported hardware
- Example invocation: "How do I connect under reset with STM32_Programmer_CLI?"

## Second-choice proposal

Use after the selected service reports not found, not documented, unavailable, unconfirmed, or insufficient evidence; fails or times out; or the user says its answer is incomplete or wrong.

1. Report the outcome as returned. Do not invent workarounds or present unsourced solutions while any applicable installed source remains untried.
2. If no listed knowledge-source tier is installed, propose other untried installed services one at a time only when their phase descriptions cover the same need. Do not propose unrelated services.
3. Give a one-sentence reason and wait for user confirmation before invoking the proposed service.
4. If the user declines, stop. After all applicable installed services have been tried without success, you may answer from LLM knowledge, clearly label it as unverified, and state that no installed service could confirm it.
5. If sources contradict each other, present each result with its source.
