# ESP-VISION plugin

The plugin combines the standalone ESP-VISION Device CLI, the official online Knowledge MCP, and one capability-oriented Skill. The Skill chooses the local CLI or documentation tools according to the task. It invokes the CLI copy stored inside the installed plugin; no device MCP server is bundled or registered.

## Install in Codex

Open [ESP-VISION in the ChatGPT plugin directory](https://chatgpt.com/plugins/plugin_asdk_app_6b0956d013048191a9794e3cd6b6f7f6?open_in_app). If the page opens in a browser, select **Open in desktop app**. Install the plugin and start a new Codex chat. You can ask for a camera example before connecting a board.

The [npm installer](#install-from-npm) is an alternative for Codex and also supports other clients.

## Requirements

Use Codex, Claude Code, or WorkBuddy, Node.js 22 or newer on PATH, a local shell executor, and network access to `https://mcp.vision.espressif.com/mcp`. Serial operations use bundled npm native bindings and require access to the selected port. Firmware flashing uses the shared esptool-js backend without host Python. Commands run on the computer that can reach the board; cloud-only execution cannot access that computer's USB port.

## Install from npm

Choose the client installed on this computer and run one command using a published package version:

```sh
npx -y @esp-vision/plugin install codex
# Or:
npx -y @esp-vision/plugin install claude
# Or:
npx -y @esp-vision/plugin install workbuddy
```

The installer validates the bundled CLI, Skill, manifests, and notices, then copies them into a stable versioned user data directory. It registers the local marketplace and installs `esp-vision@esp-vision` with the selected client's native CLI. The plugin remains available after npm clears its download cache. Start a new client session to load its Knowledge MCP and Skill.

To preview a first installation without writing files or invoking the client:

```sh
npx -y @esp-vision/plugin install codex --dry-run
```

For WorkBuddy, the installer copies the same verified runtime to the stable user data directory and prepares a WorkBuddy Skill ZIP, Knowledge MCP JSON, and setup guide under `workbuddy/<version>/`. It does not modify WorkBuddy configuration or claim that the app has activated the integration. Follow `INSTALL.md`: upload `esp-vision-development.zip` in **专家 · 技能 · 连接器 > 技能 > 添加技能 > 上传技能** (Expert · Skill · Connector > Skills > Add Skill > Upload Skill), then paste `mcp.json` under **插件 > MCP 服务器 > 配置 MCP** (Plugins > MCP Server > Configure MCP). Confirm the MCP connection and start a new conversation. The installer reports `manual-install-required` until those WorkBuddy UI steps are completed.

Use `--data-dir /absolute/path` to select another persistent data directory. To pin an installation, use `npx -y @esp-vision/plugin@0.1.0 install codex`. Repeating the same version verifies the native registration and reuses the existing files. When upgrading, the installer validates the old marketplace path and version from the native client lists and verifies the previous installer-owned bundle before changing registrations. It copies the new version first, removes and re-registers only the ESP-VISION plugin and marketplace through the native client, and leaves prior versioned files in place. Claude upgrades retain the prior installation scope and use `--keep-data`. If a native command fails, the installer reports the observed marketplace and plugin state plus a rerun path; resolve that client error and rerun the installer. The installer does not edit client configuration files directly.

### Installation identity and recovery

A version string alone does not establish that an installed directory matches the official immutable npm archive. An earlier development copy can have the same version but different manifests or missing resources; the installer rejects that mismatch rather than overwriting it. Preserve the full installer-owned runtime directory and native plugin cache before recovery, including any local changes. Use the host's native commands to uninstall the ESP-VISION plugin and remove its marketplace registration, retaining user data where supported. Confirm ownership and move the backed-up old installer-owned `plugins/<version>` directory aside, then reinstall the pinned official release and restart the host. Verify the native registrations and installed resources. Do not hand-copy missing assets, force an overwrite or discard an unrecognized directory. `@esp-vision/plugin@0.1.0` does not provide a `--repair` option.

WorkBuddy's `manual-install-required` result confirms export preparation, not native installation or activation. The legacy installer's contract remains the Skill ZIP plus separate Knowledge MCP configuration and a new conversation after both UI steps. Maintainers can also prepare the separate Expert ZIP described below; it does not change the npm install command or prove host activation.

## Device CLI and Knowledge MCP

The plugin includes a dependency-closed `cli/device-cli.mjs` bundle with npm native serial bindings, the shared esptool-js ROM adapter and original dependency notices. The Skill runs that installed copy by absolute path and selects commands for the user's request. It does not require the user to install the CLI package globally or through `npx`. The separate `@esp-vision/device-cli` npm package remains available for people who want the shell tool outside Codex or Claude Code.

The Knowledge MCP is hosted at `https://mcp.vision.espressif.com/mcp`; firmware documentation is not copied into the package. The plugin's only MCP connection is that online Knowledge MCP. Its tools provide read-only documentation lookup and do not submit issues or anonymous feedback. Report functional problems through [GitHub Issues](https://github.com/espressif/esp-vision/issues); prepare a template-based English draft and obtain user authorization before submitting it or its attachments. Follow [SECURITY.md](https://github.com/espressif/esp-vision/security/policy) for private vulnerability reporting. The Agent retains its own AI loop and uses a local shell executor for device operations.

This split is deliberate: the absence of Device MCP tools alone is not a defect and does not require another MCP wrapper. Before using hardware-specific APIs or live capture, check official knowledge against the selected board and actual firmware. Driver ISP readback is not a per-frame synchronization fence, IPA state does not establish the sensor's AE/AWB state, and advertised capture support on older firmware does not by itself guarantee capture during a running application. The packaged application workflow reference explains these boundaries and how to retain evidence of real failures.

After a CLI operation, inspect the result before retrying if it timed out, was cancelled, or returned an uncertain outcome. CLI commands release their connection when they finish. If another client owns the selected device, release that session in its owner first; do not force takeover. Cancellation does not roll back device changes or prove that a started Python program stopped.

## Host adapter contracts

| Host | Manifest and catalog | Knowledge MCP |
| --- | --- | --- |
| Codex | Portable `plugin.json`; `.agents/plugins/marketplace.json` | `mcp.json`, remote `streamable-http` |
| Claude Code | `.claude-plugin/plugin.json`; `.claude-plugin/marketplace.json` | `.mcp.json`, remote `http` |
| WorkBuddy | Local Skill ZIP uploaded through WorkBuddy UI | Separate `mcp.json`, remote `streamableHttp`; WorkBuddy UI activation required |
| Cursor export | `.cursor-plugin/plugin.json`, adapted shared Skill | `mcp.json`, fixed official HTTPS URL |
| QoderWork export | `.qoder-plugin/plugin.json`, Skill and `qoder.md` | Declarative Knowledge MCP setup |
| WorkBuddy Expert export | `.codebuddy-plugin/plugin.json`, Agent and Skill in one ZIP | Declared `.mcp.json` dependency, remote `http`; platform parsing and activation require target-host acceptance |

Codex and Claude discover the same `skills/esp-vision-development/SKILL.md`. The legacy WorkBuddy adapter receives a format-adapted copy in the ZIP, with its documented `@references/` syntax and a persistent absolute path to the installed `cli/device-cli.mjs`. Its ZIP also carries the full dependency-closed CLI, official logo and provenance, and license notices. All hosts use the same installed CLI artifact. Packaging checks manifest/version integrity, absence of an embedded device MCP, and isolated CLI `--help` and passive `inspect` runs, including the copy extracted from the WorkBuddy ZIP. This does not substitute for app activation and acceptance; WorkBuddy's Skill import and Knowledge MCP connection require the documented UI steps.

## Build and package

Build from the repository root after installing the Device CLI package dependencies:

```sh
npm --prefix host/device-cli install
npm --prefix host/esp-vision-plugin run build
npm --prefix host/esp-vision-plugin test
```

Create a release archive and SHA-256 sidecar with:

```sh
npm --prefix host/esp-vision-plugin run archive -- --output-dir "$PWD/.cache/plugin-release"
```

The archive command extracts and checks the produced archive, including the isolated CLI smoke. The main repository release workflow validates the npm tarball and registry integrity before publication. Publication uses protected main-repository CI and requires the protected `NPM_PUBLISH_TOKEN` credential. Bump the plugin version and keep both native plugin manifests aligned before a release; an existing npm version is accepted only when its registry integrity equals the generated tarball.

### WorkBuddy Expert ZIP

After building the dependency-closed plugin with `npm run build`, create the separate Expert publication artifact:

```sh
npm --prefix host/esp-vision-plugin run build:workbuddy-expert -- --output-dir "$PWD/.cache/workbuddy-expert"
```

The Node.js builder reuses the existing ZIP encoder and the validated plugin's CLI, Python helpers and license texts. It writes `esp-vision-workbuddy-expert-<version>.zip`, a SHA-256 sidecar and a receipt listing file digests, without overwriting existing artifacts. Output must be outside the plugin source. To export an already built, verified plugin from another directory, pass `--source /absolute/prebuilt/plugin`; templates still come from this checkout. No Python build script or image conversion tool is required. The committed 512×512 avatar retains the official vector camera symbol; its source and provenance accompany the export.

The ZIP contains bilingual Expert metadata with the original publisher identity **Espressif Systems (Shanghai) CO LTD**, contact `libo@espressif.com`, an Agent, preloaded Skill and its application reference, and the official Knowledge MCP dependency. Instructions use `${CODEBUDDY_PLUGIN_ROOT}` and a checked installed-Skill fallback instead of the export machine's absolute paths. No Device MCP is added. Node.js 22+ and access to the selected port are required; the bundled serial and flashing backends need no host Python.

#### Maintainer constraints

- Expert `displayName` values must be nonblank and at most **15 characters per locale**, including spaces, ASCII letters and Chinese characters. Use `ESP-Vision AI视觉` (15 characters) in Chinese and `ESP-Vision AI` (13 characters) in English; keep the manifest, Agent and Skill names consistent.
- Expert versions must be at most **20 characters**. Candidate versions use the pipeline ID; retain the full source SHA in `BUILD-PROVENANCE.json` and the receipt instead of extending the version.
- Keep the Chinese listing description at 40–50 characters and explicitly describe the ESP32-based scope; include `ESP32` in keywords and visible bilingual tags.
- Enforce these constraints in packaging and release validation, test accepted/rejected boundaries, and inspect the actual final ZIP's metadata before delivery. Any new platform parser constraint reported by the user must be recorded in this component guide and added to validation before another ZIP is supplied. Do not claim WorkBuddy parsing or activation without platform evidence.

This is a candidate for the [WorkBuddy Expert upload workflow](https://open.workbuddy.cn/docs/expert). The local tests validate ZIP integrity, portable metadata, retained CLI/licenses and mock serial execution from a path containing spaces. They do not establish platform parsing, publisher eligibility, avatar approval, WorkBuddy Agent/Skill activation, root substitution/resource retention, Knowledge connection, Windows/macOS behavior or real-device operation. Verify those in the target portal and desktop before publication. The builder performs no upload, host installation or device operation; it neither publishes nor replaces npm `0.1.0`.

### Release distribution

GitLab remains the only npm publisher: `publish_plugin_npm` runs on protected master after the release manifest changes and the checked Plugin archive passes. Plugin npm publication is independent of firmware tags and Knowledge npm releases. The release archive bundles the integrity-verified published CLI, which must bundle the resolved Core recorded in Plugin metadata. If both CLI and Plugin release together, CI waits for CLI publication before packaging Plugin. Knowledge has no Core/CLI compatibility pins. GitHub does not receive the npm publication token or run npm publish.

The GitHub `Plugin release packages` workflow builds and tests the same shared sources on pull requests and release-tag pushes (`v<major>.<minor>[.<patch>]` or date tags). A tag build exports WorkBuddy Expert, QoderWork and Cursor ZIPs, SHA-256 sidecars and the WorkBuddy receipt, with the tag commit embedded as provenance. A separate job downloads those exact artifacts, rechecks checksums/CRC/source identity and attaches them to the matching GitHub Release. If it does not exist, create a draft for maintainer review. Existing release notes, publication state and unrelated assets are preserved; identical named assets are reused and conflicting bytes fail without overwrite. No marketplace submission occurs. GitLab still builds review candidates, but no longer publishes WorkBuddy ZIPs to its Registry/Release.

Use the GitHub Release assets for permanent downloads; Actions/GitLab job artifacts are temporary. Publish the draft when the overall release is ready, then submit the unchanged WorkBuddy/QoderWork ZIPs to their portals and use the complete Cursor payload for its public distribution repository. Tag-triggered attachment does not imply firmware qualification, host acceptance or marketplace approval.

### Official specification review (2026-10-27)

Checked the live [Expert specification](https://open.workbuddy.cn/docs/expert), its downloadable template and the [Skill specification](https://open.workbuddy.cn/docs/skill) against the actual CI archive, not just source templates. Directory references, required bilingual metadata, Agent identity/profession, Skill fields, three tags/prompts, first-prompt equality, MCP dependency/icon resolution and the PNG's dimensions/size match the documented structure. The archive tests exercise these fields and referenced files together.

Rechecked the linked example ZIP on 2026-11-02: it declares forbidden Agent `tools`, omits required Agent bilingual display name/profession, uses an older category, references a missing avatar, omits the root README, has a 139-character Chinese listing description and uses a default prompt different from its first quick prompt. Follow the current written specification: omit Agent `tools`, use `02-Engineering` and retain the referenced avatar. Keep the Chinese listing description at 50 characters (including spaces and punctuation), derived into the packaged Skill from the Expert overlay, and keep the default prompt equal to the first quick prompt in both locales. Do not copy the sample wholesale. A pending review without an explicit error does not establish a parsing failure or identify the platform review stage. The 15-character name and 20-character version limits remain additional constraints observed from actual platform rejections; the public field table does not state them.

The official camera-symbol avatar satisfies technical image checks; its acceptance under the platform's illustration-style requirement is pending marketplace review. The page does not specify `${CODEBUDDY_PLUGIN_ROOT}` substitution or guarantee retention of arbitrary CLI resources. Keep the documented installed-Skill fallback and verify both behaviors in WorkBuddy. ZIP validation cannot establish parsing, activation or listing approval.

### Internal testing before a release

Every successful MR/branch `plugin_checks` job exports a **WorkBuddy Expert candidate** artifact link. Open that job's artifacts browser and download the ZIP, `.sha256` and `.receipt.json` from `.cache/workbuddy-expert/`; they expire after one month. This CI export does not upload anything to WorkBuddy or a registry. To reproduce CI identity locally, add `--ci` to the builder with `CI_COMMIT_SHA` set to the full source SHA and `CI_PIPELINE_ID` set to a positive test identifier.

Candidate manifests use a unique Expert version such as `0.1.0-dev.1730541`, using the GitLab pipeline ID to distinguish builds within this project; the plugin/npm source version remains `0.1.0`. All Expert versions must fit WorkBuddy's 20-character limit. The builder checks candidate, release and local versions before writing artifacts, and the release publisher checks the limit again before network writes; oversized versions fail explicitly instead of being truncated. The receipt and embedded `BUILD-PROVENANCE.json` retain the full source SHA, source version, Expert version and candidate pipeline. Use those identities and the checksum when reporting results; a shared npm version is not proof that two candidates contain the same code. Do not overwrite an installed same-version development directory or reuse a stale host cache. Keep candidates separate, preserve any local changes, use the host's supported removal/replacement process when necessary, and confirm the version and retained resources after restarting the host.

For local acceptance, inspect the archive and run its bundled CLI `--help` after extraction. For host acceptance, use an authorized unpublished Expert draft in the [WorkBuddy Open Platform](https://open.workbuddy.cn/) and its available configuration/debugging flow. The [Expert specification](https://open.workbuddy.cn/docs/expert) documents the package format; it does not establish a desktop local-ZIP import UI. Verify the actual portal/account and desktop testing entry before proceeding. Uploading a draft is separate from submission, approval and marketplace publication. Test Agent/Skill loading, Knowledge connection, root substitution, retained CLI files, a path containing spaces and the target OS; perform real-device checks only against an explicitly selected endpoint. Record untested items instead of claiming activation.

### Release attachments

On a release tag, the same `plugin_checks` builder uses the normalized tag as its Expert version (`2026.10.27` → `2026.10.27`, `v1.2` → `1.2.0`) while preserving the independent npm source version. Release bytes embed the full source SHA and original tag, without a pipeline number, so retrying the same tag/source produces the same artifact. Expert versions follow repository releases instead of reusing the npm version as a host-cache identity. Normalized tag aliases such as `v1.2` and `v1.2.0` denote the same Expert version and must not identify different payloads.

GitHub Actions now owns permanent ZIP publication. Its release-tag build uses that normalized Expert version and attaches the unchanged ZIP/checksum/receipt to the matching GitHub Release, alongside QoderWork and Cursor packages. GitLab's former `publish_workbuddy_expert` job is removed; the older Registry helper is retained for compatibility tests but is no longer scheduled. See Release distribution above. This plugin workflow does not wait for GitLab firmware qualification; a missing GitHub Release is created as a draft so the maintainer can coordinate final publication.

Expert publication follows the existing firmware release gate but does not add files to the DL firmware bundle, invoke npm publication, replace immutable npm `0.1.0`, or publish to the WorkBuddy marketplace. Independent master-based npm publication retains its immutable-package checks.

## QoderWork candidate export

Maintainers can prepare the separate QoderWork Plugin candidate after building the bundled CLI: `npm run build:qoderwork -- --output-dir <absolute-artifact-directory>` from this package directory. Keep outputs outside the source tree. See the [QoderWork maintainer guide](qoderwork/MAINTAINER.md), [candidate overview](qoderwork/README.md) and [Knowledge MCP setup/dependency notes](qoderwork/CONNECTORS.md). `plugin_checks` retains the ZIP and SHA-256 sidecar as CI artifacts.

The candidate uses `.qoder-plugin/plugin.json`, a QoderWork Skill and `qoder.md` role instructions with the unchanged local CLI and licenses. It preserves npm `0.1.0` and the existing installers. QoderWork client structure precheck, installed resource retention, activation, Knowledge dependency handling and public marketplace review remain unverified; the builder neither installs nor submits a release.

## Cursor Plugin export

Build the existing CLI closure, then run `npm run build:cursor -- --output-dir <absolute-artifact-directory>` from this package directory. The resulting ZIP contains a complete `esp-vision/` directory with `.cursor-plugin/plugin.json`, the adapted shared Skill, official Knowledge MCP, local CLI and licenses. Copy that directory to `~/.cursor/plugins/local/`, reload Cursor, and verify it in Customize. See the [Cursor user guide](cursor/README.md) and [maintainer requirements](cursor/MAINTAINER.md). CI retains the ZIP and checksum under `.cache/cursor-plugin/` for one month.

Cursor's official marketplace accepts a public Git repository containing the complete distribution payload. The offline ZIP is suitable for local import/testing and staging that repository; it does not submit a listing. Local-import policy, same-name marketplace precedence, Skill activation, Knowledge connection and real device behavior need host verification. This adapter does not add an `install cursor` command to the existing npm installer or change the published npm 0.1.0 payload.

## Shared sources and platform adapters

Five hosts (Codex, Claude Code, WorkBuddy, QoderWork and Cursor) use one device implementation and one device workflow. Change the shared source first; platform adapters must not introduce host-specific device logic or fork the common Skill body.

| Concern | Authoritative source | Derived views / allowed differences |
| --- | --- | --- |
| Device operations | `host/device-core` and `host/device-cli` | All plugin payloads copy the same built CLI, Python adapters and license closure |
| Version and publisher metadata | `package.json` version; root `plugin.json` identity/publisher/homepage/license/keywords | `scripts/host-manifests.mjs` generates/checks Codex version and Claude metadata; export overlays cannot redefine shared identity |
| Official knowledge endpoint | Root `mcp.json` | Claude/legacy WorkBuddy configs are generated; export adapters only change the host transport/setup representation |
| Capability and device policy | `skills/esp-vision-development/SKILL.md` and its shared application-workflow reference | Only installation bindings, frontmatter/localization and reference syntax vary; Agent/role wrappers delegate to this Skill |
| Export mechanics | `scripts/export-common.mjs` | One validated payload collector, normalized modes, provenance/inventory/checksum and non-overwriting ZIP writer |
| Platform constraints | Small `cursor/`, `qoderwork/`, `workbuddy/expert/` overlays | Display names, host schema/paths, WorkBuddy limits/avatar and independent Qoder/Expert versions remain platform-specific |

The platform `plugin.json` templates are partial overlays, not standalone distribution manifests. Never hand-edit the generated Claude/legacy MCP compatibility views; rebuild and run `check:package` to detect drift. Shared-source tests alter the canonical policy and metadata in a fixture and verify propagation to all five hosts, including both WorkBuddy formats. Root AGENTS.md remains a navigation guide.

## Firmware-specific Knowledge

By default, the shared Skill inspects the explicitly selected device through the bundled CLI and passes the exact `result.identity.firmwareVersion` to every Knowledge content tool. Its `scripts/knowledge-version.mjs` helper validates the successful inspection envelope; it never opens a device or guesses a version. Refresh the selection after flashing, switching devices or reconnecting. For offline questions, ask for a target firmware version before offering the update/fallback choice.

Knowledge 0.2 supports `list_firmware_versions`, required `firmwareVersion` and optional immutable `snapshotVersion`. For unknown/missing firmware or an unavailable snapshot, including unlisted development suffixes, offer an official firmware update and wait for the user's choice. Only after an explicit decline, invoke the helper with `--declined-firmware-update` and the decoded `list_firmware_versions` JSON on stdin to select the catalog-designated `latestFirmwareVersion` and its active snapshot. Pass both returned versions to Knowledge and explain the compatibility uncertainty. No silent fallback is allowed; silence, failed updates and catalog failures do not authorize it. Reset the choice after switching devices, reconnecting or flashing. All supported exports retain this Skill and helper; export tests do not establish activation in each host application. Firmware-tagged GitHub ZIP attachments remain distribution artifacts and do not trigger npm publication.
