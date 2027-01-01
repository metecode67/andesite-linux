"""Opt-in trial boot jobs must not weaken the serial/publishing boot gate."""
from pathlib import Path
import re
import unittest


TOP = Path(__file__).resolve().parents[2]
WORKFLOW = TOP / ".github/workflows/build.yml"
TRIALS = ("image_trial", "boot_desktop", "boot_standard", "trial_verified")
TRIAL_IF = "${{ !inputs.publish && inputs.parallel-boot }}"
SUCCESS_IF = (
    "${{ !inputs.publish && inputs.parallel-boot && "
    "needs.image_trial.result == 'success' && "
    "needs.boot_desktop.result == 'success' && "
    "needs.boot_standard.result == 'success' }}"
)


def jobs_from(workflow):
    body = workflow.split("\njobs:\n", 1)[1]
    pattern = re.compile(r"(?m)^  ([a-z_]+):\n")
    matches = list(pattern.finditer(body))
    jobs = {}
    for i, match in enumerate(matches):
        name = match[1]
        if name in jobs:
            raise ValueError("duplicate job " + name)
        end = matches[i + 1].start() if i + 1 < len(matches) else len(body)
        jobs[name] = body[match.end():end]
    return jobs


def steps_from(job):
    return re.split(r"(?m)^      - ", job.split("\n    steps:\n", 1)[1])[1:] if (
        "\n    steps:\n" in job) else []


def header(job):
    return job.split("\n    steps:\n", 1)[0]


def condition(job):
    # The current workflow uses only simple job if scalars and folded >-.
    value = re.search(r"(?m)^    if: (.*)$", header(job))
    if value is None:
        return None
    if value[1] != ">-":
        return value[1].strip()
    following = header(job)[value.end():].splitlines()[1:]
    return " ".join(line.strip() for line in take_indented(following))


def take_indented(lines):
    for line in lines:
        if not line.startswith("      "):
            break
        yield line


class ParallelTrialWorkflow(unittest.TestCase):
    def setUp(self):
        self.workflow = WORKFLOW.read_text()
        self.jobs = jobs_from(self.workflow)

    def step(self, job, needle):
        steps = steps_from(self.jobs[job])
        found = [(i, s) for i, s in enumerate(steps) if needle in s]
        self.assertEqual(len(found), 1, (job, needle))
        return found[0]

    def success_only(self, step):
        # No explicit status check: GitHub's implicit success() must apply.
        self.assertNotRegex(step, r"(?m)^(?:        )?if:")
        self.assertNotIn("continue-on-error:", step)

    def needs(self, name, value):
        self.assertIn("    needs: " + value, header(self.jobs[name]).splitlines())

    def test_opt_in_routes_preserve_publish_gate(self):
        self.assertRegex(self.workflow, r"(?m)^      parallel-boot:\n"
                         r"        description: .*\n"
                         r"        type: boolean\n        default: false$")
        self.needs("image", "packages")
        self.assertEqual(condition(self.jobs["image"]),
                         "${{ inputs.publish || !inputs.parallel-boot }}")
        self.needs("publish", "image")
        self.assertEqual(condition(self.jobs["publish"]), "inputs.publish")
        self.assertIn("    permissions:\n      contents: write", self.jobs["publish"])
        for name, dependency in (("image_trial", "packages"),
                                 ("boot_desktop", "image_trial"),
                                 ("boot_standard", "image_trial"),
                                 ("trial_verified", "[image_trial, boot_desktop, boot_standard]")):
            self.needs(name, dependency)
            self.assertEqual(condition(self.jobs[name]), SUCCESS_IF if name == "trial_verified" else TRIAL_IF)
            self.assertNotIn("secrets.", self.jobs[name])
            self.assertNotIn("contents: write", self.jobs[name])
            self.assertNotIn("    continue-on-error:", header(self.jobs[name]))
            checkout = steps_from(self.jobs[name])[0]
            self.assertIn("uses: actions/checkout@", checkout)
            self.assertIn("ref: ${{ github.sha }}", checkout)
            self.assertIn("persist-credentials: false", checkout)
        # The existing serial path still runs both profiles and the publish
        # job depends on that success; split jobs are never prerequisites.
        for profile in ("desktop", "standard"):
            self.step("image", ".github/scripts/boot-image.sh " + profile)

    def test_trial_producer_is_seed_free_and_immutable(self):
        ji = header(self.jobs["image_trial"])
        cache, cs = self.step("image_trial", "uses: actions/cache/restore@")
        self.assertIn("restore-keys: ${{ env.KEY }}-", cs)
        self.assertIn("fail-on-cache-miss: true", cs)
        pre, ps = self.step("image_trial", "package-slice-ready.sh --require-ready")
        build, bs = self.step("image_trial", "run: .github/scripts/images.sh")
        self.assertIn("PUBLISH: 'false'", bs)
        manifest, ms = self.step("image_trial", "id: manifest")
        self.assertTrue(cache < pre < build < manifest)
        for s in (ps, bs, ms):
            self.success_only(s)
        self.assertIn('--attempt "$GITHUB_RUN_ATTEMPT"', ms)
        self.assertIn("sha256sum build/trial-manifest.json", ms)
        self.assertIn("producer_attempt: ${{ steps.manifest.outputs.producer_attempt }}", ji)
        self.assertIn("manifest_sha256: ${{ steps.manifest.outputs.manifest_sha256 }}", ji)
        for role in ("desktop", "standard", "repo"):
            i, upload = self.step("image_trial", f"name: unverified-trial-{role}-${{{{ github.run_attempt }}}}")
            self.assertGreater(i, manifest)
            self.success_only(upload)
            self.assertIn(f"id: {role}_artifact", upload)
            self.assertIn("build/trial-manifest.json", upload)
            self.assertIn("retention-days: 3", upload)
            self.assertIn("if-no-files-found: error", upload)
            self.assertNotIn("overwrite: true", upload)
            self.assertIn(f"{role}_id: ${{{{ steps.{role}_artifact.outputs.artifact-id }}}}", ji)
            self.assertIn(f"{role}_digest: ${{{{ steps.{role}_artifact.outputs.artifact-digest }}}}", ji)

    def producer_env(self, name):
        h = header(self.jobs[name])
        for field in ("producer_attempt", "manifest_sha256", "desktop_id",
                      "desktop_digest", "standard_id", "standard_digest", "repo_id", "repo_digest"):
            self.assertIn(f"TRIAL_{field.upper()}: ${{{{ needs.image_trial.outputs.{field} }}}}", h)

    def binding_flags(self, step):
        for flag, var in (("version", "DISTRO_VERSION"), ("commit", "GITHUB_SHA"),
                          ("run", "GITHUB_RUN_ID"), ("attempt", "TRIAL_PRODUCER_ATTEMPT"),
                          ("manifest-sha256", "TRIAL_MANIFEST_SHA256")):
            self.assertIn(f'--{flag} "${var}"', step)
        for role in ("desktop", "standard", "repo"):
            for field in ("id", "digest"):
                self.assertIn(f'--{role}-{field} "$TRIAL_{role.upper()}_{field.upper()}"', step)

    def downloads(self, name, roles, guard):
        steps = steps_from(self.jobs[name])
        actual = [s for s in steps if "uses: actions/download-artifact@" in s]
        self.assertEqual(len(actual), len(roles))
        ids = []
        for role in roles:
            i, download = self.step(name, f"artifact-ids: ${{{{ needs.image_trial.outputs.{role}_id }}}}")
            self.assertGreater(i, guard)
            self.assertIn("digest-mismatch: error", download)
            self.assertNotRegex(download, r"(?m)^          (?:name|pattern|github-token|repository|run-id):")
            self.success_only(download)
            ids.append(i)
        return max(ids)

    def test_profiles_check_exact_inputs_then_boot_then_receipt(self):
        for role in ("desktop", "standard"):
            with self.subTest(role=role):
                job = "boot_" + role
                self.producer_env(job)
                pre, ps = self.step(job, "trial-handoff.py check-producer")
                self.binding_flags(ps)
                self.assertIn('exit 1', ps)
                self.success_only(ps)
                last = self.downloads(job, (role, "repo"), pre)
                verify, vs = self.step(job, "trial-handoff.py verify ")
                # Two subset verifications share one step, including signed repo.
                self.assertEqual(vs.count("trial-handoff.py verify "), 2)
                self.assertIn(f"--profile {role}", vs)
                self.assertIn("--profile repo", vs)
                self.assertIn("--root build/trial-profile --manifest build/trial-profile/trial-manifest.json", vs)
                self.assertIn("--root build/trial-repo --manifest build/trial-repo/trial-manifest.json", vs)
                self.assertIn('--manifest-sha256 "$TRIAL_MANIFEST_SHA256"', vs)
                boot, bs = self.step(job, ".github/scripts/boot-image.sh " + role)
                receipt, rs = self.step(job, "trial-handoff.py receipt ")
                self.assertTrue(last < verify < boot < receipt)
                for s in (vs, bs, rs):
                    self.success_only(s)
                self.assertIn("sudo ANDESITE_NO_KVM=1", bs)
                self.binding_flags(rs)
                self.assertIn('--boot-attempt "$GITHUB_RUN_ATTEMPT"', rs)
                self.assertIn(f"--profile {role}", rs)
                self.assertIn("receipt: ${{ steps.receipt.outputs.receipt }}", header(self.jobs[job]))

                # Both suites retain their evidence independently on failed boot
                # as well as success, without executing on cancellation.
                evidence, es = self.step(job, f"name: boot-tests-{role}-${{{{ github.run_attempt }}}}")
                self.assertTrue(boot < evidence < receipt)
                self.assertIn("${{ always() && !cancelled() && (steps.boot.outcome == 'success' || "
                              "steps.boot.outcome == 'failure') }}", es)
                paths = [p.strip() for p in es.splitlines() if p.startswith("            build/")]
                self.assertCountEqual(paths, [f"build/test/boot-results/{role}/" + p for p in (
                    "**/*.png", "**/*.ppm", "**/*.log", "**/qemu.err", "**/command")])
                self.assertIn("retention-days: 14", es)

    def test_complete_pair_requires_two_receipts_and_verified_payloads(self):
        job = "trial_verified"
        h = header(self.jobs[job])
        self.producer_env(job)
        for role in ("desktop", "standard"):
            self.assertIn(f"TRIAL_{role.upper()}_RECEIPT: ${{{{ needs.boot_{role}.outputs.receipt }}}}", h)
        guard, gs = self.step(job, "trial-handoff.py verify-receipts")
        self.binding_flags(gs)
        self.assertIn('--verification-attempt "$GITHUB_RUN_ATTEMPT"', gs)
        self.assertIn("exit 1", gs)
        self.success_only(gs)
        last = self.downloads(job, ("desktop", "standard", "repo"), guard)
        verify, vs = self.step(job, "trial-handoff.py verify ")
        self.assertEqual(vs.count("trial-handoff.py verify "), 3)
        self.assertIn("id: verify_inputs", vs)
        self.assertIn("sha256sum build/trial/verification.json", vs)
        for role in ("desktop", "standard", "repo"):
            self.assertIn(f"--profile {role}", vs)
            self.assertIn(f"--root build/trial/{role} --manifest build/trial/{role}/trial-manifest.json", vs)
        self.success_only(vs)
        uploads = []
        for role in ("images", "repo"):
            self.assertIn(f"cmp build/trial/verification.json build/{role}/verification.json", vs)
            i, us = self.step(job, f"          name: {role}\n")
            self.assertGreater(i, verify)
            self.success_only(us)
            self.assertIn(f"id: {role}_artifact", us)
            self.assertIn(f"build/{role}/verification.json", us)
            self.assertIn("if-no-files-found: error", us)
            uploads.append(i)
        self.assertLess(last, verify)
        seal, ss = self.step(job, "trial-handoff.py seal ")
        self.assertGreater(seal, max(uploads))
        self.success_only(ss)
        self.assertIn("VERIFICATION_SHA256: ${{ steps.verify_inputs.outputs.verification_sha256 }}", ss)
        self.assertIn('--verification-sha256 "$VERIFICATION_SHA256"', ss)
        for role in ("images", "repo"):
            for field in ("id", "digest"):
                self.assertIn(f"VERIFIED_{role.upper()}_{field.upper()}: "
                              f"${{{{ steps.{role}_artifact.outputs.artifact-{field} }}}}", ss)
        marker, ms = self.step(job, "name: verified-trial-${{ github.run_attempt }}")
        self.assertGreater(marker, seal)
        self.success_only(ms)
        self.assertIn("path: build/trial/complete.json", ms)
        self.assertIn("if-no-files-found: error", ms)
        for name in ("image_trial", "boot_desktop", "boot_standard"):
            self.assertNotRegex(self.jobs[name], r"(?m)^          name: (?:images|repo)$")


if __name__ == "__main__":
    unittest.main()
