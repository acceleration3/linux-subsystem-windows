import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).parent))
import winrt_abi_gen as gen

HEADER = pathlib.Path(__file__).parent.parent / "src/agent/winget/include/lsw/winget/abi.hpp"


class PinterfaceIid(unittest.TestCase):
    def test_known_windows_iids(self):
        self.assertEqual(gen.selftest(), 0)

    def test_winget_instances_match_widl(self):
        # The IIDs widl computes for the same instances from Wine's windows.foundation.idl.
        install_result = "rc(Microsoft.Management.Deployment.InstallResult;{0d00ed2d-448b-58c4-8e12-5bb808845fa5})"
        install_progress = (
            "struct(Microsoft.Management.Deployment.InstallProgress;"
            "enum(Microsoft.Management.Deployment.PackageInstallProgressState;i4);u8;u8;f8;f8)"
        )
        args = f"{install_result};{install_progress}"
        p = gen.PINTERFACES
        cases = {
            f"pinterface({{{p['Windows.Foundation.IAsyncOperationWithProgress`2']}}};{args})":
                "90db1db2-4308-5069-9c0f-57a2e90c0deb",
            f"pinterface({{{p['Windows.Foundation.AsyncOperationProgressHandler`2']}}};{args})":
                "dd4c40f3-4d78-5962-a75e-ad288b556a38",
            f"pinterface({{{p['Windows.Foundation.AsyncOperationWithProgressCompletedHandler`2']}}};{args})":
                "143a149f-821f-5f8b-a6d6-a308c350ef8d",
        }
        for signature, iid in cases.items():
            self.assertEqual(str(gen.pinterface_iid(signature)), iid)

    def test_vendored_header_carries_them(self):
        text = HEADER.read_text()
        self.assertIn("Iid<IAsyncOperationWithProgress_InstallResult_InstallProgress> { static constexpr GUID value = "
                      "GUID{0x90db1db2, 0x4308, 0x5069", text)
        # The interface IIDs winget's PowerShell module hard-codes.
        self.assertIn("Iid<IPackageManager> { static constexpr GUID value = GUID{0xb375e3b9, 0xf2e0, 0x5c93", text)
        self.assertIn("Iid<IInstallOptions> { static constexpr GUID value = GUID{0x6ee9db69, 0xab48, 0x5e72", text)


if __name__ == "__main__":
    unittest.main()
