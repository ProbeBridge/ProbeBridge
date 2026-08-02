# ESP32-P4 static-photo HDR algorithm selection

## Decision

Use a small, fixed-point RAW10 pipeline based on published PPNE radiance
estimation and photographic tone mapping.  Keep the estimator and tone mapper
behind `hbprobe_hdr.h` so a later accelerator or library can replace it without
changing UVC or sensor control.

This is not a preference for custom code.  The directly reusable open-source
implementations were rejected only after checking their license, input domain,
working-set size, and target assumptions.

## Implementations audited

| Candidate | License | Useful property | Why it is not linked directly on ESP32-P4 |
|---|---|---|---|
| OpenCV `MergeDebevec`, `MergeRobertson`, `MergeMertens`, `TonemapReinhard` | BSD-3-Clause source headers / Apache-2.0 project | Mature reference implementation and tests | Operates on demosaiced Mats, produces full-frame `CV_32F` intermediates, splits channels, and Mertens builds image/weight pyramids. A 1080p three-frame RGB working set exceeds 100 MB before the camera/UVC buffers. |
| `image-hdr` 0.6 | Apache-2.0 | Implements the PPNE paper in Rust | Uses `ndarray<Array3<f32>>`, Rayon, cloned full-frame radiance arrays, and demosaiced RGB. It also lacks saturation rejection in the merge kernel. Direct use exceeds memory and adds a Rust/image ecosystem to an ESP-IDF C firmware. |
| HDRMerge | GPL-3.0-or-later | RAW-domain selection, saturation masks and feathering | GPL static integration is incompatible with the intended firmware distribution model; the application also depends on Qt/LibRaw and full-frame float/mask storage. No code is copied. |
| Khronos OpenVX sample implementation 1.3.2 | Apache-2.0 | Portable vision graph reference | No multi-exposure HDR merge or photographic tone-map node exists in the sample implementation, and ESP32-P4 has no OpenVX target backend. |
| Google HDR+ paper/data | Paper and CC dataset; production implementation is proprietary | Strong RAW burst architecture | The released material is a paper and dataset, not production source. Its FFT alignment and Wiener merge target equal-exposure bursts and motion, outside the agreed static three-bracket scope. |

At 1920x1080, one RGB float frame is 24.88 MB. Three input frames plus one
output already require 99.53 MB, without weights, channel splits, pyramids, the
7.78 MB CSI RAW buffers, the UVC Still buffer, or codec buffers. The current P4
product therefore cannot run the desktop implementations unchanged.

## Selected research basis

- P. Hanji, F. Zhong, R. K. Mantiuk, *Noise-Aware Merging of High Dynamic
  Range Image Stacks without Camera Calibration*, ECCV Workshops 2020,
  equation 12 (PPNE). For non-clipped linear RAW samples under fixed gain,
  sum photon counts and divide by total exposure. The paper reports PPNE close
  to full maximum-likelihood estimation and without the shadow bias of
  hat-shaped weights.
- E. Reinhard et al., *Photographic Tone Reproduction for Digital Images*,
  SIGGRAPH 2002. Use a photographic shoulder in luminance and preserve color
  ratios. The embedded version uses a bounded 64-pixel adaptation grid instead
  of full floating-point Gaussian pyramids.

## Product constraints encoded in the implementation

- Merge packed BGGR RAW10 before demosaic and JPEG.
- Hold analog/digital gain and white balance constant; vary shutter only.
- Use actual programmed exposure values after clamping, not assumed EV ratios.
- Exclude only samples near sensor saturation; retain near-black measurements
  to avoid positive shadow bias.
- Stream with three 16-bit Bayer line buffers and a small adaptation grid.
- No alignment or motion detector, per the static-photo-only requirement.
- JPEG is encoded once from the final RGB565 image.

## Upstream references

- OpenCV merge source: https://github.com/opencv/opencv/blob/4.x/modules/photo/src/merge.cpp
- OpenCV tone-map source: https://github.com/opencv/opencv/blob/4.x/modules/photo/src/tonemap.cpp
- image-hdr: https://github.com/anshap1719/image-hdr
- HDRMerge: https://github.com/jcelaya/hdrmerge
- OpenVX sample implementation: https://github.com/KhronosGroup/OpenVX-sample-impl
- PPNE paper: https://www.cl.cam.ac.uk/research/rainbow/projects/noise-aware-merging/2020-ppne-mle.pdf
- HDR+ paper: https://research.google/pubs/burst-photography-for-high-dynamic-range-and-low-light-imaging-on-mobile-cameras/
