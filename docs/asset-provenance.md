# Asset provenance

## Historical icon (superseded 2026-11-13)

The following entry describes the previous
`src/WindowsApp/src/assets/tsumugi-drive.ico`, preserved in the UI-change
baseline under `.validation/ui-hybrid-20261113/before/`.

- Purpose: Windows application and taskbar icon for Y-TEC Tsumugi Drive.
- Design direction: three continuously identifiable strands, each with a fixed
  green, blue, or violet color, woven once to express 「3つの工程を、ひとつに」.
- Source: user-directed OpenAI Image Generation output, 2026-08-29.
- External source material: none.
- Branding: this is an official Y-TEC brand asset.  `TRADEMARKS.md` continues
  to govern official-build and branding claims; this record does not narrow
  the Apache-2.0 rights granted for the source and object code.

## Generated UI artwork adopted 2026-11-13

- User request: replace menu and storage pictograms with generated raster art;
  preserve the approved three-thread logo identity; include HDD, SATA SSD and
  M.2 NVMe SSD artwork and a matching application icon.
- Creation: built-in `image_gen`, 2026-11-13. The approved original UI concept
  and generated HDD were the identity/material references. No third-party
  artwork, real disk information or personal data was supplied to generation.
- Original PNGs and exact prompts:
  `output/imagegen/tsumugi-ui-20261113/generation-record.json` and its sibling
  PNG files. The first single-crossing logo was superseded by the corrected
  double-crossing mark matching the approved endpoint order.
- Adopted assets: three-thread mark, application icon, HDD, SATA SSD, M.2 NVMe
  SSD, clone, create image, restore image, boot repair, rescue media and
  diagnostics. No generated text is used for controls or safety messages.
- Native resources: `src/UiSupport/resources/brand/` contains normalized PNG
  previews and build-owned BGRA resources. `scripts/Generate-BrandIcon.py`
  only fits/resamples and converts the generated art into embedded resources
  and the Windows ICO; it does not draw substitute icons. Source colors and
  alpha are retained. Windows and WinPE need no new image codec or network
  dependency to display them. SHA-256s and conversion sizes are in
  `output/imagegen/tsumugi-ui-20261113/packaging-record.json`.
- Storage pictures are illustrative. The existing bus/model hints choose
  their appearance only; they do not prove media type or authorize disk I/O.
- Brand use and official-build claims remain subject to `TRADEMARKS.md`.
  This adoption does not change source licensing, third-party conditions,
  trademark rights or the release/hardware-acceptance status.

日本語: 2026-11-13の本人依頼により、メニュー6種、HDD・SATA SSD・M.2 NVMe SSD、
三本糸ロゴとアプリアイコンを組込み画像生成で制作。三本の色と両端の並びを保ち、
元画像・プロンプト・ハッシュを記録した。Pythonは採用画像のサイズ・形式変換にのみ使い、
図形による代替描画は行わない。文言は画像へ焼き込まず、既存の日英表示を維持する。
