# Replay decoder dependency

This directory holds the production Go source, module metadata and license from icza/screp v1.13.4. It supplies the replay decoder for the viewer. The original project is licensed under Apache 2.0. [Pinned upstream source](https://github.com/icza/screp/tree/v1.13.4) · [License](LICENSE)

The local decoder correction is in `repparser/repdecoder/legacy.go`. A legacy section can contain a mixture of compressed and uncompressed blocks. The decoder already copied a stored block into its output but skipped advancing the output position and decoded-byte count. A following block would overwrite it. The correction advances both positions by the number of bytes copied. The section-header reader now returns the recorded checksum. The legacy path compares it with the reconstructed bytes before passing them to the parser. Keep the regression on original replay bytes when updating this dependency.

The local ShieldBattery section reader also decodes the executable build from bytes 2 through 5, following its two-byte format version. Tests in the root module construct synthetic section payloads. [Payload regressions](../../cmd/screpsections/compatibility_test.go)
