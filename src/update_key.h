// Public half of the release signing key (ECDSA P-256). The private half is the GitHub
// Actions secret XRPT_SIGNING_KEY. release.yml signs with it and refuses to publish when the
// two do not match.
#pragma once

#ifndef XRPT_UPDATE_KEY
static const char XRPT_UPDATE_KEY[] =
    "-----BEGIN PUBLIC KEY-----\n"
    "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEAz9XL+NZ2t8DCZGFcMBBmM4CIoTK\n"
    "slig3phqsNbQG6upHO/TO+vwPu+WpndznpOlDmlp5eSLXUE9dmagdhlaxg==\n"
    "-----END PUBLIC KEY-----\n";
#endif
