# golazo99 CI environment: ONE long-lived container on the CI server (192.168.2.214, container golazo99-ci).
# Its own act_runner (label arch-ci:host) runs every ci.yml job directly inside it, so the packages are
# installed once here instead of in a throwaway container per job, and /ci + /tmp are RAM (tmpfs), so
# checkouts and builds never touch the server's disk. Rebuild the image when deps.sh changes; see README.md.
FROM gitea/act_runner:latest AS runner
FROM archlinux:latest
COPY deps.sh /tmp/deps.sh
RUN /tmp/deps.sh package lint && pacman -S --noconfirm --needed nodejs catatonit && pacman -Scc --noconfirm && \
    useradd -m builder && rm /tmp/deps.sh
COPY --from=runner /usr/local/bin/act_runner /usr/local/bin/act_runner
COPY entrypoint.sh /usr/local/bin/ci-entrypoint
ENTRYPOINT ["catatonit", "--", "/usr/local/bin/ci-entrypoint"]
