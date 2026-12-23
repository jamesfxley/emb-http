# SPDX-License-Identifier: MIT
# The freestanding probe checks linking and supplies the footprint image
# (AR-15).
house_cxx_add_cross_probe(emb_http_probe PACKAGE emb_http
    SOURCE http_probe.cpp
    LIBRARIES emb_http::core
)

# The umbrella target excludes the bench and the test double, so a second probe
# links them (AR-15).
house_cxx_add_cross_probe(emb_http_extras_probe PACKAGE emb_http
    SOURCE extras_probe.cpp
    LIBRARIES emb_http::bench emb_http::testing
)
