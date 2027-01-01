# TO-DO

Goal: consolidate Experience and monitoring into Fabric, then retire Supervisor only after telemetry and feedback parity is proven.

## Experience Storage And Inspection

- [x] Default the configurable Experience database to `$ROS_HOME/fabric_experience.sqlite`, or `$HOME/.ros/fabric_experience.sqlite` when `ROS_HOME` is unset; keep runtime and core plugin paths consistent.
- [x] Add a configurable Experience identity and readiness service and verify it against isolated Fabric.
- [x] Export the database after stopping Fabric and verify that the GUI can inspect the resulting SQLite backup read-only.
- [x] Expose bounded startup graph snapshots and prompt-audit and generated-plan reads through configurable Fabric services; isolated idle tests cover paging, restart, and a locked database.
- [x] Integrate the startup graph services into the GUI and verify them against isolated idle Fabric without GUI database access.
- [x] Integrate prompt-audit and generated-plan reads into the GUI, bound to the selected Fabric instance; verify against isolated idle Fabric.
- [x] Expose bounded, instance-bound Experience history snapshots and integrate them into the GUI; verify refresh and database-lock failure against isolated idle Fabric.
- [x] Verify connected history and artifact reads, SQLite contention, and gated file I/O during a synthetic running plan with isolated capability stubs.
- [ ] Verify inspection under actual slow storage and sustained concurrent load, including writer impact and recovery; the gated test does not establish a wall-clock guarantee.
- [ ] Support refreshed graph snapshots when graph updates or recalculations are implemented; startup snapshots do not change during a Fabric instance's lifetime.
- [x] Provide a bounded online export of the built-in Experience database, prompt audits, and generated plans using an isolated worker; verify a synthetic running plan with gated database and artifact I/O.
- [x] Cover independent service-object export snapshots and client service-loss handling; this does not verify multiple deployed instances or cross-container recovery.
- [ ] Verify online export on actual slow storage, under sustained load, across containers, and with production security policies and plugins.
- [ ] Define and implement explicitly confirmed online-only updates, with validation, concurrency and uncertain-outcome handling; do not expose unrestricted table writes.
- [ ] Document and verify deployment access controls. Capabilities2 connection ownership does not authenticate ROS service clients; its security documentation describes proposed ROS security measures.
- [ ] Verify concurrency, service loss, multiple instance configuration, export integrity, permissions, and isolated end-to-end operation.

## Plan Lifecycle Design

- [ ] Validate partial plan setup cleanup across failures. Explicit use, connect, and trigger results are checked, with focused client tests.
- Local fake-service tests verify client claim release is idempotent after rejected connection and trigger requests; runtime orchestration, connection removal, and bond recovery remain unverified by those tests.
- [ ] Track each plan's bond, acquired capabilities, connections, and completion state independently; evaluate an `active_plan` structure and map before enabling concurrent execution. The client now synchronizes concurrent claims and separate-bond cleanup; shared action and service runners still use common per-execution state and cannot safely execute overlapping plans.
- [ ] Remove a completed plan's connections and ownership, and break only that plan's bond during completion; make cleanup idempotent and preserve bond-break recovery.
- [x] Agree on handoff semantics: retaining shared resources requires the next plan to acquire them before the previous plan releases its bond; otherwise a gap and restart are possible. Sequential handoff implements this ordering.
- [ ] Test shared-capability handoff, completion without a successor, partial failure, cancellation, and overlapping plans once supported.

## Validation Snapshot

Previous broad runtime check: 2026-10-22, ROS Jazzy, default workspace install. Broad build and test results below remain from 2026-10-21.

- 2026-11-04 live TurtleBot run: pose acquisition, model-backed plan generation, sequential handoff, and navigation to the generated waypoint succeeded. Nav2 and SLAM stayed running until the successor completed. An earlier generated plan selected the generic waypoint provider and failed due to a conflicting Nav2 dependency; deterministic provider selection remains open. Cleanup logged attempts to cancel already-completed action goals. This does not validate overlapping plans or other failure and cancellation paths.

- 2026-10-28 focused update: consolidated the knowledge core plugin as `fabric::KnowledgeCoreGraphRag`, corrected Experience parameter namespaces, rebuilt the affected plugins and server, and passed focused plugin and opt-in component lifecycle tests. The component test uses an empty registry and does not prove execution or bond formation. Previously ignored configured planner and scoring values now take effect; model-backed and parity gates remain open.

- The original 20 selected runtime packages build without legacy Experience/Supervisor roots. The additionally approved `fabric_capabilities` completion-runner package also builds into the default install.
- The full Fabric package gate passes, including formatting and opt-in component integration: 110 aggregate records, 0 errors, 0 failures, 16 skipped. Earlier validator and monitor suites passed 19 and four behavioral cases respectively.
- Feedback regression tests cover score-field preservation, invalid requests, retry after a failed terminal write, duplicate-terminal suppression, and completed/failed/timed-out/cancelled outcomes. Battery replay verifies per-instance intervals and cleanup; these are not end-to-end parity proofs.
- Both component integration cases pass: initialization followed by explicit unload, and container shutdown with Fabric still loaded. Two live launch-proxy tests pass for main/child process measurements and concurrent launches.
- The isolated standard-config smoke passes fresh-core creation, plugin loading, readiness, status publication, bond formation, and clean standalone SIGINT shutdown of both Fabric and capabilities2.
- Smoke limits: isolated HOME/working directory, empty registry, harmless startup-plan override, local model-service stubs instead of prompt_bridge. Missing scan paths and invalid empty-plan runner requests mean this is not a normal capability-execution test. No paid inference or real robot capabilities were exercised.
- Optional runnable metadata is now guarded in both descriptor and provider-details conversion. Regression tests pass for absent/null/empty definitions and runtime parameters; Fabric rebuilds into the default install.
- The completion-only smoke now parses all 27 installed runnable descriptors without the missing-`definition` error. Startup subsequently stops during knowledge-core construction with `Tokenize service reported failure` from the empty local model stub; the plan still does not execute, and shutdown remains clean.
- Workspace executable-source and manifest scans found no active legacy Supervisor/Experience consumers. Documentation still contains old names/examples; consumers outside this workspace have not been audited.
- Full runtime decomposition, terminal-feedback parity, live battery/resource attribution, and model/hardware workflows remain open. Retirement is not complete.

Build from `src/fabric`, `src/capabilities2`, `src/prompt_tools`, `src/fabric_generator_prompttools`, and the approved `src/fabric_capabilities`. After shared plugin-interface changes, explicitly rebuild all runtime plugins; `--packages-up-to fabric_server` alone misses dynamically loaded consumers. Source the default install before tests. Enable component integration with `FABRIC_RUN_INTEGRATION_TESTS=1` and use an isolated `ROS_DOMAIN_ID`.

## Stage 5: Packaging And Migration

- [x] Unify Fabric executable/component packaging, dependencies, Python installation, and test targets.
- [x] Migrate copied Experience modules, scripts, imports, and service names to Fabric ownership.
- [x] Use Fabric's internal parser and `CapabilityClient` runnable metadata instead of legacy interface plugins.
- [x] Add passing Python entry-point and wrapper smoke coverage.

## Stage 6: Runtime Decomposition

- [x] Extract feedback, planning, score/explanation, status, telemetry, and Experience configuration helpers into `fabric_server/include/fabric_server/utils/`.
- [x] Split initialization, generation, selection, and result completion into smaller orchestration helpers.
- [x] Narrow queue/completion state access and remove legacy external Experience-server naming.
- [x] Extract external feedback read/merge/write and terminal-feedback finalization into existing helpers, with focused persistence regression tests.
- [ ] Finish narrowing `server.hpp` to ROS interfaces, worker lifecycle, plugin loading, and high-level orchestration.
- [ ] Finish isolating the remaining Experience services and generation/scoring flows from plan dispatch; feedback persistence has been extracted.
- [ ] Validate parsing, validation, and dispatch behavior throughout the remaining refactor; avoid unrelated policy changes.

## Stage 7: Launch And Configuration

- [x] Make `fabric_server/launch/fabric.launch.py` the unified entry point; remove separate Experience launch, readiness shim, and Supervisor inclusion.
- [x] Consolidate Experience, monitoring, battery, plugin, and model settings in `fabric_server/config/fabric.yaml`.
- [x] Remove obsolete Experience package-share lookups and normalize plugin names and parameter namespaces.

## Stage 8: Monitoring And LLM Ownership

Ownership rules: capabilities2 owns capability facts and event history. Fabric monitors collect and normalize telemetry; Fabric Experience owns scoring, persistence, and policy. Keep cross-source analytics and stop-safety decisions out of capabilities2.

### Implemented

- [x] Publish authoritative capability events and snapshots from capabilities2.
- [x] Consume and reconstruct capability lifecycle/run evidence in Fabric's `CapabilityEventMonitor`.
- [x] Publish execution truth on `/fabric/status` and consume it with `ExecutionStatusMonitor`.
- [x] Add `MonitorBase` and load resource, execution, capability-event, rosout, and diagnostics monitors in Fabric.
- [x] Move battery subscription, reading validation, and low/critical warnings into `BatteryMonitor`, configured through `BatteryMonitor.enable` and `BatteryMonitor.topic`; retain execution attribution and persistence in Fabric. Monitor and component-lifecycle regressions pass; the earlier missing `Fabric::shutdownRuntime()` rebuild blocker is superseded by the successful build and lifecycle gates above. Actual-execution battery validation remains open.
- [x] Route log/diagnostic output through monitor plugins instead of duplicate server subscriptions; drop the Dynamics/Odom path.
- [x] Share `LlmAnalysisBase` prompt, embedding, and tokenization operations across monitoring, generation, and CoreGraphRAG; keep PromptTools wiring outside `fabric_base`.
- [x] Use Fabric-owned `SystemStatus` types instead of `supervisor_msgs/SystemStatus`.
- [x] Implement plan/instance correlation, run-evidence accumulation, log/fault enrichment, related-node tracking, battery intervals, and stop-safety helpers.
- [x] Preserve execution identity as `plan_id + "/" + instance_id + "/" + capability_name`.
- [x] Derive persisted terminal outcomes from run evidence rather than treating every non-completed state as cancelled.
- [x] Consume launch-proxy resource snapshots and test subscription, plugin loading, field preservation, and native conversion.
- [x] Stop standalone workers and bonds before ROS context shutdown; cancel pending LLM/snapshot waits and cover unanswered snapshot cancellation with a regression test.
- [x] Use `MultiThreadedExecutor::spin()` with coordinated cancellation in both standalone executables.
- [x] Initialize Fabric components after shared ownership exists and explicitly clean up runtime ownership on unload or context pre-shutdown.
- [x] Retain pending terminal evidence when persistence fails; finalize only after successful writes and suppress subsequent duplicate terminal snapshots.

### Remaining

- [ ] Audit collection/normalization boundaries so monitoring remains reusable independently of scoring and persistence.
- Audit note: resource, battery, event, execution, rosout, and diagnostics monitors collect data independently; Fabric's monitor-ingestion worker passes their results to telemetry aggregation and Experience. Rosout and diagnostics summaries still depend on the shared analysis plugin. Their pending per-source buffers have no explicit bound while analysis is stalled; both stop methods join their worker, so arbitrary adapters that ignore shutdown can delay shutdown. Retention and overflow behavior need an agreed policy and load tests.
- [ ] Validate deferred log analysis cannot stall plan execution under load or unavailable model services.
- Log and diagnostics monitors now fall back when the analysis plugin throws and recover on subsequent success. Local tests do not establish bounded queues or behavior under a stalled plugin and sustained load.
- [ ] Resolve any telemetry-field gaps found by core-update, feedback, stop-safety, and correlation parity tests.
- [ ] Keep terminal-outcome and stop-safety policy changes deferred until parity validation passes.

## Stage 9: Supervisor Retirement Gate

- [x] Build and start the selected integrated runtime without legacy Experience/Supervisor source roots or Supervisor launch dependencies.
- [x] Implement Fabric-owned aggregation and terminal-outcome/stop-safety helpers; runtime parity is still pending.
- [ ] Prove every triggered run produces exactly one terminal outcome with sufficient evidence for Experience/RAPFS feedback persistence.
- [ ] Prove terminal outcomes and stop-safety decisions match required semantics without Supervisor messages.
- [ ] Prove capability activity, Fabric state, logs, and related nodes remain correctly correlated.
- [x] Scan workspace executable sources and manifests for legacy Supervisor/Experience consumers; none found in the scan.
- [ ] Audit deployed/external Supervisor consumers and migrate or adapt only where needed; update stale documentation examples.
- [ ] Complete parity gates before declaring Supervisor fully retired.

## Stage 10: Integration Validation

### Build And Test Gates

- [x] Build the 20 selected runtime packages into the default workspace install.
- [x] Build the additionally approved `fabric_capabilities` package for a harmless completion-only execution test.
- [x] Rebuild affected Experience and dynamically loaded plugins after interface/class-name changes.
- [x] Pass Fabric behavioral tests, Python smoke tests, flake8, and the other non-uncrustify CTest gates.
- [x] Pass focused core, estimator, planner, scorer, validator, and monitor tests.
- [x] Pass the isolated unified-launch smoke using existing standard config files and local model stubs.
- [x] Verify fresh-core startup, status publication, bond formation, and clean native standalone shutdown.
- [x] Fix the three Fabric uncrustify divergences and pass the full package test suite, including opt-in component integration.
- [ ] Clear `fabric_gui` flake8 failures before treating it as an integration gate; the latest package check reported 2,060 findings before the focused snapshot-module cleanup.
- [x] Validate initialized component unload and active-component container shutdown with standard configs and local model stubs.
- [x] Fix runnable-metadata handling of missing/null/empty YAML definitions and runtime parameters, with descriptor/provider regression coverage.
- [ ] Supply successful local model-stub responses for knowledge-core initialization, then rerun the completion-only plan through normal dispatch.
- [ ] Investigate PromptBridge's repeated `Prompt family not found` errors and configure a working model backend before rerunning the model-backed launch; the 2026-10-22 OpenAI request was rejected for exhausted credits.
- [x] Correct the stale `/opt/ros/humble/share` capability scan path for ROS Jazzy; the installed launch configuration uses `/opt/ros/jazzy/share`.
- [x] Report post-readiness knowledge-core initialization failures separately from capabilities2 readiness failures; an isolated missing-plugin test verifies readiness and no capability operations.

### Runtime Gates

- [ ] Validate parameter/order checks reject malformed plans through the integrated runtime; validator unit coverage already passes.
- [x] Reject empty scalar capability options and unsupported option types without undefined behavior; focused capabilities2 event tests cover both cases.
- [ ] Validate end-to-end plan generation, score explanation, and terminal feedback persistence.
- [x] Align the inspector's live scoring endpoint with `/fabric/experience/score`.
- [x] Replay capability lifecycle snapshots to verify separate battery intervals for instances, interval retention, and per-plan cleanup.
- [ ] Validate battery-topic ingestion and per-capability intervals during actual capability execution.
- [x] Run live proxy tests for main/child process resource production and concurrent local launches.
- [ ] Validate Fabric resource attribution, shared processes, and terminal samples. LaunchRunner currently uses provider/interface references, not a unique execution identity; do not infer attribution from them alone.
- [ ] Validate full model-backed and hardware workflows when authorized.

### Completion-Only And Parity Procedure

These are pending integration steps, not evidence that the completion-only plan
has executed or that Supervisor can be retired:

The component lifecycle fixture contains completion, gated demo, default-plan,
and TurtleBot recovery paths. It starts a capabilities server and component
container with inherited environment settings; it is not itself proof of network
or endpoint isolation. Its local tokenizer stub now supports deterministic
character-aligned encode/decode and is tested without starting the fixture.
Review discovery, all inherited ROS paths and peers, registry/provider allowlists,
startup plans, plugins, and endpoints before any execution test.

1. Use an isolated ROS domain, HOME, working directory, and fresh databases.
	Source the rebuilt workspace, use the existing harmless completion-only plan,
	and exclude robot drivers, motion commands, external model services, and paid
	inference. Record the selected config, package revisions, and logs.
2. Inspect the configured knowledge-core and model service interfaces and make
	local stubs return valid, deterministic responses for every request used by
	initialization, including tokenization. Match the actual service types and
	response shape; record any additional calls instead of assuming empty
	responses are successful.
3. Start the unified Fabric launch once, including its capabilities server and
	proxy, with the isolated configuration and stubs. Distinguish readiness from
	subsequent knowledge-core initialization and verify both before submission.
4. Submit the completion-only plan through normal dispatch. Observe its plan ID,
	bond, capability acquisition, trigger, completion, terminal status, and
	cleanup; assert no robot capability or unintended launch was started. Test
	shutdown and retain logs. Loading or validating the plan alone does not pass.
5. Add fault cases for failed initialization, acquisition/trigger failure,
	cancellation, persistence retry, and repeated terminal events. Verify each
	execution has exactly one durable terminal outcome and correct plan/instance
	correlation; do not discard evidence after a failed write.
6. Compare execution status, events, logs, related nodes, battery intervals,
	resource samples and stop-safety decisions against agreed Supervisor behavior.
	Identify gaps and missing telemetry explicitly, including external/edge-owned
	processes and missing or stale battery samples. Verify actual execution and
	authorized hardware separately; simulated success is not hardware parity.
7. Audit external Supervisor consumers and complete the above evidence gates
	before retirement. Separately configure a real model backend and test
	generation, scoring, and feedback end to end when available and authorized.

## Deferred Analysis

- [ ] Compare detailed versus community retrieval prompts.
- [ ] Re-run RAPFS evaluation/calibration; report constraint violations and rejection reasons separately from ranking quality.
- [ ] Calibrate prediction transforms, record checkpoint/version, and tune retrieval/explanation/prompt selection from results.
- [ ] Give semantic validation access to core-backed node descriptions.
- [ ] Estimate per-capability resource distributions and enable resource-cost scoring/peak feasibility only after telemetry validation.

## Next Steps

1. Supply valid local model-stub responses and get the harmless completion-only plan through normal dispatch. For a model-backed rerun, first resolve PromptBridge family lookup errors and backend availability; the latest launch passed tokenization but failed core construction on exhausted OpenAI credits. Do not treat plan loading as execution proof.
2. Finish Experience service/generation isolation while preserving dispatch behavior.
3. Validate end-to-end feedback and battery telemetry; establish reliable launch-to-execution identity before claiming resource attribution.
4. Audit deployed consumers, refresh legacy documentation examples, and complete Supervisor parity gates.
5. Run deferred model, policy, and calibration work after integration stabilizes.