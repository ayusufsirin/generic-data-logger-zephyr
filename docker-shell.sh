#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ZEPHYR_BUILD_IMAGE="${ZEPHYR_BUILD_IMAGE:-zephyrprojectrtos/zephyr-build:latest}"
EXTRA_GROUP_ARGS=()

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

HOST_GITCONFIG="${HOME}/.gitconfig"
HOST_GIT_CREDENTIALS="${HOME}/.git-credentials"
HOST_CA_CERT_DIR="${HOME}/Documents/CACert"

CONTAINER_GITCONFIG="/home/user/.gitconfig"
CONTAINER_GIT_CREDENTIALS="/home/user/.git-credentials"
CONTAINER_CA_BUNDLE="/home/user/.local/share/certs/local-ca-bundle.crt"

cp "${HOST_GITCONFIG}" "${TMP_DIR}/gitconfig"

MOUNTS=(
  -v /dev:/dev
  -v /dev/bus/usb:/dev/bus/usb
  -v "$PROJECT_DIR:/project"
  -v "${TMP_DIR}/gitconfig:${CONTAINER_GITCONFIG}:ro"
)

DOCKER_ENV=()

if getent group dialout >/dev/null; then
  EXTRA_GROUP_ARGS+=(--group-add "$(getent group dialout | cut -d: -f3)")
fi

if getent group uucp >/dev/null; then
  EXTRA_GROUP_ARGS+=(--group-add "$(getent group uucp | cut -d: -f3)")
fi

if [[ -f "${HOST_GIT_CREDENTIALS}" ]]; then
  MOUNTS+=(-v "${HOST_GIT_CREDENTIALS}:${CONTAINER_GIT_CREDENTIALS}:ro")
fi

if [[ -d "${HOST_CA_CERT_DIR}" ]]; then
  # Start with the system CA bundle from the container image so that
  # public root CAs (DigiCert, Let's Encrypt, …) remain trusted.
  SYSTEM_CA="/etc/ssl/certs/ca-certificates.crt"
  docker run --rm --entrypoint cat "$ZEPHYR_BUILD_IMAGE" "$SYSTEM_CA" \
    >"${TMP_DIR}/local-ca-bundle.crt" 2>/dev/null || true

  # Append any local / corporate CA certs.
  for cert in "${HOST_CA_CERT_DIR}"/*.crt; do
    [[ -f "${cert}" ]] || continue
    printf '\n' >>"${TMP_DIR}/local-ca-bundle.crt"
    cat "${cert}" >>"${TMP_DIR}/local-ca-bundle.crt"
  done

  if [[ -s "${TMP_DIR}/local-ca-bundle.crt" ]]; then
    MOUNTS+=(-v "${TMP_DIR}/local-ca-bundle.crt:${CONTAINER_CA_BUNDLE}:ro")
    DOCKER_ENV+=(
      -e "GIT_SSL_CAINFO=${CONTAINER_CA_BUNDLE}"
      -e "SSL_CERT_FILE=${CONTAINER_CA_BUNDLE}"
      -e "REQUESTS_CA_BUNDLE=${CONTAINER_CA_BUNDLE}"
    )
  fi
fi

if (($# > 0)); then
  docker run --rm -it \
    --privileged \
    "${EXTRA_GROUP_ARGS[@]}" \
    --network host \
    "${MOUNTS[@]}" \
    "${DOCKER_ENV[@]}" \
    -w /project \
    "$ZEPHYR_BUILD_IMAGE" \
    "$@"
else
  docker run --rm -it \
    --privileged \
    "${EXTRA_GROUP_ARGS[@]}" \
    --network host \
    "${MOUNTS[@]}" \
    "${DOCKER_ENV[@]}" \
    -w /project \
    "$ZEPHYR_BUILD_IMAGE" \
    bash
fi
