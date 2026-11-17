"""One audit's immutable snapshot binding without per-case source-tree scans."""
from contextlib import contextmanager
from pathlib import Path

from mir_originals import _snapshot as source
from reference_parity import CaptureError, digest


class SnapshotIdentity:
    def __init__(self, path, full_verify):
        self.path = path.resolve()
        self.full_verify = full_verify
        self.proof = self.full_verify(self.path)
        self.inventory = self.proof["author_snapshot"]["files"]
        if not isinstance(self.inventory, dict):
            raise CaptureError("Scheduled audit requires a named snapshot inventory")

    def checked_manifest(self):
        if digest(self.path) != self.proof["manifest_sha256"]:
            raise CaptureError("Native snapshot manifest changed")
        return {**self.proof}

    def checked_binary(self, proof, binary):
        binary = Path(binary).resolve()
        if not binary.is_relative_to(self.path.parent):
            raise CaptureError("Executed binary is not a native snapshot member")
        name = binary.relative_to(self.path.parent).as_posix()
        expected = self.inventory.get(name)
        if not expected or digest(binary) != expected:
            raise CaptureError("Executed binary is not bound to native snapshot hash")
        proof["bound_binary"] = {"path": str(binary), "relative_path": name, "sha256": expected}
        return proof

    def verify(self, path, binary=None):
        if Path(path).resolve() != self.path:
            return self.full_verify(path, binary)
        proof = self.checked_manifest()
        return proof if binary is None else self.checked_binary(proof, binary)

    def verify_end(self):
        self.checked_manifest()
        self.full_verify(self.path)


@contextmanager
def verified_snapshot(path):
    """Use the legacy proof protocol with one complete before/after inventory check."""
    full_verify = source.verify_snapshot
    identity = SnapshotIdentity(path, full_verify)
    source.verify_snapshot = identity.verify
    try:
        yield
    finally:
        source.verify_snapshot = full_verify
        identity.verify_end()
