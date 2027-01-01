# Real-board readings

A release is refused until every reading it needs has a line here.
`python tools/proof/device.py` lists what is missing. CLAUDE.md says how to take each reading.

| Board | Reading | Commit read | Result | Note |
|---|---|---|---|---|
| v3 | update | c495431 | pass | 2.9.0 to this build over Wi-Fi: on trial, then kept; settings identical |
| v4 | update | c495431 | pass | 2.9.0 to this build over Wi-Fi: on trial, kept at about 61 s; settings identical |
| v3 | boot | c495431 | pass | 10 minutes, live price in every sample, no restart |
| v4 | boot | c495431 | pass | 10 minutes in send mode, live price in every sample, no restart |
| v3 | screen | c495431 | pass | maintainer compared all five views |
| v4 | screen | c495431 | pass | maintainer compared receive-only views and all five normal views |
| v3 | update | 160dae1 | pass | 2.10.0 to this build over Wi-Fi: on trial, then kept; settings identical |
| v4 | update | 160dae1 | pass | 2.10.0 to this build over Wi-Fi: on trial, then kept; settings identical |
| v3 | boot | 160dae1 | pass | 10 minutes, live price in every sample, no restart; 3 update checks ok |
| v4 | boot | 160dae1 | pass | 10 minutes in send mode, live price in every sample, no restart |
