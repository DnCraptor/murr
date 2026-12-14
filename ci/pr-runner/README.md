# PR runner (rbx1)

Pull requests, forks included, build the full matrix before they can merge to
`main`. The jobs run on rbx1 in throwaway containers (label `frank-sdk-pr`).
Pushes to `main` stay on the trusted runners `rbx1-frank-sdk-1..3` (label
`frank-sdk`, user `frank-ci`).

- **A container per job.** `frank-sdk-pr@N` (N = 1..3) registers a one-job
  (JIT) runner, starts a fresh `frank-sdk-pr` container for it and removes it
  after the job. A job that takes longer than 2 hours is killed.
- **Inside the container.** An unprivileged user, no capabilities, no sudo, no
  host mounts, 1.5 CPU, 4 GB, 1024 processes. The image holds the same toolchain
  as `/opt/frank-ci`: Debian 12 arm-none-eabi GCC 12.2, Pico SDK 2.2.0 and a
  built picotool 2.2.0.
- **Network** (`frank-sdk-pr-firewall`). Outbound HTTPS (443) only. rbx1 itself,
  private and link-local ranges, and the fleet servers in `blocked-hosts` are
  blocked: they trust rbx1's address, and container traffic leaves with it. A
  slot checks the rules before each container and starts nothing without them.
- **Token.** `/etc/frank-sdk-pr/token` is a fine-grained token for
  rh1tech/murr only, with Administration: read and write (to create JIT
  runners). It is root-only and never enters a container.
- **Trusted runners.** A pull request runs its own copy of the workflow and can
  name any label. So the trusted runners run `trusted-job-started.sh` as their
  job-started hook, and it refuses everything except a push to `main`.
- **Gate.** Branch protection on `main` requires the `gate` job, which passes
  only when every build job passed, with the branch up to date with `main`. An
  admin can still bypass it.

Install or update, on rbx1, from this directory: `sudo ./install.sh` (it builds
the image, installs the firewall, units and hook, and starts the slots once the
token exists). To rebuild the image after a toolchain change, run it again.
