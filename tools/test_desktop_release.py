import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zipfile
from unittest.mock import patch
import desktop_release as pub
import engine_identity as identity
import hashlib


class Publisher(unittest.TestCase):
    def test_waygate_release_rejects_swordfare_helpers(self):
        with tempfile.TemporaryDirectory() as temp:
            package = Path(temp) / "manual.zip"
            for platform, suffix in [("linux-x86_64", ""), ("windows-x86_64", ".exe")]:
                for helper in ["swordfare-runner", "swordfare-preflight"]:
                    with zipfile.ZipFile(package, "w") as archive:
                        archive.writestr("waygate" + suffix, b"launcher")
                        archive.writestr(helper + suffix, b"not part of the release")
                    with self.assertRaisesRegex(ValueError, "Unexpected file"):
                        pub.inspect(package, dict(product="waygate", platform=platform, edition="launcher"))

    def test_offline(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            key, public = root/"test.key", root/"test.pub"
            subprocess.run(["openssl","genrsa","-out",key,"2048"],check=True)
            subprocess.run(["openssl","rsa","-in",key,"-pubout","-out",public],check=True)
            binary = root/"ReCaver-light"
            binary.write_bytes(Path(sys.executable).read_bytes())

            def run(*args):
                with patch.object(sys,"argv",["desktop","--ledger",str(root/"desktop.sqlite"),*map(str,args)]), \
                     contextlib.redirect_stdout(io.StringIO()) as out:
                    pub.main()
                return json.loads(out.getvalue())

            with patch.object(pub,"public",return_value=public):
                for product,edition in [("recaver","light"),("waygate","launcher")]:
                    options = ["reserve",product,"--platform","linux-x86_64","--edition",edition,
                               "--version","0.1.0","--build",35]
                    self.assertEqual(run(*options)["sequence"],1)
                    with self.assertRaises(ValueError):
                        run(*options)
                args=["recaver","--sequence",1]
                sidecar=binary.with_name(binary.name+identity.SUFFIX)
                caps=dict(build="ReCaver 1.3 build35 (absolute 4754, fixture)",absoluteBuild=4754,variant="light",rcsp=1,explicitMods=True)
                manifest=identity.create_manifest(caps,hashlib.sha256(binary.read_bytes()).hexdigest(),{},
                    channel="beta",platform="linux",architecture="x86_64",edition="light",build=4754)
                sidecar.write_bytes(identity.seal(manifest,key,public))
                run("package",*args,"--files",binary,sidecar)
                run("inspect",*args)
                run("seal",*args,"--key",key)
                with self.assertRaises(ValueError):
                    run("seal",*args,"--key",key)
                self.assertEqual(run("renew",*args,"--key",key)["sequence"],2)
                self.assertTrue(run("withdraw","recaver","--sequence",2,"--key",key)["withdrawn"])
                with self.assertRaises(ValueError):
                    run("renew",*args,"--key",key)


if __name__ == "__main__":
    unittest.main()
