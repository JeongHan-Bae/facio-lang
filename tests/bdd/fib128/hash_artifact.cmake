file(SHA256 "${ARTIFACT}" digest)
file(WRITE "${DIGEST_FILE}" "${digest}\n")
