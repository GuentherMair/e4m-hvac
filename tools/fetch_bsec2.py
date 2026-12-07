#!/usr/bin/env python3
"""Fetch Bosch BSEC2 (precompiled, proprietary) into vendor/bsec2/.

Source: github.com/boschsensortec/Bosch-BSEC2-Library. Use implies accepting
the Bosch licence in vendor/bsec2/LICENSE.md. Never commit the result.
"""
import sys

import vendorlib

TAG = "1.10.2610"
URL = ("https://github.com/boschsensortec/Bosch-BSEC2-Library/archive/"
       "refs/tags/%s.zip" % TAG)

FILES = {
    "LICENSE.md": "LICENSE.md",
    "src/esp32s3/libalgobsec.a": "esp32s3/libalgobsec.a",
    "src/inc/bsec_datatypes.h": "inc/bsec_datatypes.h",
    "src/inc/bsec_interface.h": "inc/bsec_interface.h",
    "src/inc/bsec_interface_multi.h": "inc/bsec_interface_multi.h",
}
PINS = {
    "LICENSE.md": "a9b03ad36f2dba9f81668a4080437d4853bc3e93a62c5e20d51b9581fdb173ca",
    "esp32s3/libalgobsec.a": "3ed07f5e0bdcb6832de72ff6c6e7ba2b7dcd3ccaa85fd659bce718568d1a34e6",
    "inc/bsec_datatypes.h": "a632c78ca4e38ad7773fe3493ecb2ff2054a0a5eec429c091db9bfe7ed55f927",
    "inc/bsec_interface.h": "7643d4dbc0958c9403d5477eb73f9453e54cf69d3ba99cab1c877a0cd4570ae1",
    "inc/bsec_interface_multi.h": "fc0dc1ade47bc7659f8291bb7bb5a74a689876adf8f738d516fe54c1c492dc7a",
}

if __name__ == "__main__":
    sys.exit(vendorlib.fetch("bsec2", URL, "", FILES, {"src/config": "config"}, PINS))
