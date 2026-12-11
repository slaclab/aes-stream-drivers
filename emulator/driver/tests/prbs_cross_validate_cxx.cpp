/**
 *----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 *----------------------------------------------------------------------------
 * Description:
 *    Main for the Phase 1 kernel-vs-userspace PRBS cross-validation
 *    harness.  Closes phase success criterion #4 by proving, byte for
 *    byte, that:
 *
 *      (a) emu_prbs_flfsr matches an independent userspace LFSR
 *          (taps {1,2,6,31}) across 1,000,000 iterations at a known
 *          seed (0xCAFEBABE).
 *
 *      (b) emu_prbs_gen_data(buf, 4096, 0) matches PrbsData::genData
 *          (buf, 4096) frame-for-frame -- the canonical userspace
 *          reference from common/app_lib/PrbsData.cpp; PrbsData's
 *          default constructor leaves _sequence=0, so this comparison
 *          does not require private-field access.
 *
 *      (c) emu_prbs_gen_data(buf, 4096, seed) matches the
 *          [seed][length_words][flfsr...] frame layout for two
 *          additional non-zero seeds (0xCAFEBABE, 0xDEADBEEF) using
 *          the same userspace LFSR as (a), and PrbsData::processData
 *          accepts each of those frames.  A non-zero seed is where the
 *          library's taps are actually checked: at seed 0 the LFSR
 *          stays 0 for any tap set.
 *
 *      (d) emu_prbs_gen_data(buf, 4096, 0xFFFFFFE9) succeeds.  The
 *          generator used to return (int)(sequence + 1u), which is
 *          -22 == -EINVAL at that sequence; gpu_engine's RX tick took
 *          it as a failure and stalled forever.  Asserting a 0 return
 *          here pins the plain 0/-errno contract.
 *
 *      (e) PrbsData in 16-bit mode (taps {1,2,4,15}) accepts the frames
 *          its own genData produces.  No application in this repository
 *          uses 16-bit mode, so this is its only coverage.
 *
 *    Any divergence at any iteration/byte causes the binary to exit
 *    non-zero after printing the exact mismatch site.  The program
 *    exits 0 on full agreement.
 *----------------------------------------------------------------------------
 * This file is part of the aes_stream_drivers package. It is subject to
 * the license terms in the LICENSE.txt file found in the top-level directory
 * of this distribution and at:
 *    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
 * No part of the aes_stream_drivers package, including this file, may be
 * copied, modified, propagated, or distributed except according to the terms
 * contained in the LICENSE.txt file.
 *----------------------------------------------------------------------------
 **/

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cerrno>
#include <vector>

#include "PrbsData.h"

extern "C" {
   uint32_t harness_emu_flfsr(uint32_t input);
   int      harness_emu_gen(uint8_t *buf, size_t size, uint32_t sequence);
   int      harness_emu_process(const uint8_t *buf, size_t size);
}

// Userspace LFSR reference with the same taps PrbsData's default ctor
// installs ({1, 2, 6, 31}).  This is algorithmically identical to
// PrbsData::flfsr() but reimplemented here because PrbsData::flfsr is
// private; the PrbsData::genData comparison below exercises the real
// library code, so this local copy only needs to be spec-equivalent.
static uint32_t userspace_flfsr(uint32_t input) {
   static const uint32_t taps[4] = {1, 2, 6, 31};
   uint32_t bit = 0;
   for (int i = 0; i < 4; i++)
      bit ^= (input >> taps[i]) & 1u;
   return (input << 1) | bit;
}

// 1M-iteration LFSR equivalence: the phase-success gate.
static int compare_flfsr_1M(uint32_t seed) {
   uint32_t k = seed;
   uint32_t u = seed;
   const uint64_t N = 1000000ULL;

   for (uint64_t i = 0; i < N; i++) {
      k = harness_emu_flfsr(k);
      u = userspace_flfsr(u);
      if (k != u) {
         fprintf(stderr,
            "flfsr mismatch at iter=%llu seed=0x%08x "
            "kernel=0x%08x userspace=0x%08x\n",
            static_cast<unsigned long long>(i),
            seed, k, u);
         return 1;
      }
   }
   printf("flfsr: %llu iterations agree (seed=0x%08x, final=0x%08x)\n",
          static_cast<unsigned long long>(N), seed, k);
   return 0;
}

// Direct PrbsData::genData vs emu_prbs_gen_data byte-for-byte check at
// seed=0, the seed a fresh PrbsData generates from.  The LFSR stays 0 at
// this seed for any tap set, so this only checks the two header words
// and the frame layout; compare_frame_at_seed() checks the taps against
// the library.
static int compare_frame_against_prbsdata(size_t size) {
   std::vector<uint8_t> kbuf(size, 0);
   std::vector<uint8_t> ubuf(size, 0);

   // emu_prbs_gen_data returns 0 on success or -EINVAL on a size
   // violation; any non-zero value is an error.
   const int kret = harness_emu_gen(kbuf.data(), size, 0u);
   if (kret != 0) {
      fprintf(stderr, "kernel emu_prbs_gen_data returned %d at seed=0\n", kret);
      return 1;
   }

   PrbsData pd;  // default ctor: width=32, taps={1,2,6,31}, _sequence=0
   pd.genData(ubuf.data(), static_cast<uint32_t>(size));

   if (std::memcmp(kbuf.data(), ubuf.data(), size) != 0) {
      for (size_t i = 0; i + 4 <= size; i += 4) {
         const uint32_t *k = reinterpret_cast<const uint32_t *>(&kbuf[i]);
         const uint32_t *u = reinterpret_cast<const uint32_t *>(&ubuf[i]);
         if (*k != *u) {
            fprintf(stderr,
               "frame mismatch (emu vs PrbsData::genData) at word=%zu "
               "byte=%zu: kernel=0x%08x userspace=0x%08x\n",
               i / 4, i, *k, *u);
            return 1;
         }
      }
      return 1;
   }
   printf("frame: %zu-byte frame agrees with PrbsData::genData (seed=0)\n",
          size);

   // Round-trip: feed the kernel-generated frame into the userspace
   // verifier.  If the layout has any subtle byte order / length-word
   // disagreement, processData catches it.  PrbsData's processData is
   // stateful (it advances _sequence); run it on a fresh instance.
   PrbsData pd_rx;
   if (!pd_rx.processData(kbuf.data(), static_cast<uint32_t>(size))) {
      fprintf(stderr,
         "PrbsData::processData rejected the kernel-generated frame "
         "(seed=0, size=%zu)\n", size);
      return 1;
   }
   printf("frame: PrbsData::processData accepts the kernel-generated "
          "frame (seed=0)\n");
   return 0;
}

// Arbitrary-seed frame check.  The kernel frame is compared byte for byte
// with the userspace LFSR reference (PrbsData::genData cannot be primed to
// an arbitrary seed without private access) and then handed to
// PrbsData::processData, which takes the seed from the frame and so
// checks the kernel LFSR against the library's own taps.
static int compare_frame_at_seed(uint32_t seed, size_t size) {
   std::vector<uint8_t> kbuf(size, 0);
   std::vector<uint8_t> ubuf(size, 0);

   // Success is exactly 0.  In particular seed=0xFFFFFFE9 must not read
   // as -EINVAL (the old (int)(sequence + 1u) return did).
   const int kret = harness_emu_gen(kbuf.data(), size, seed);
   if (kret != 0) {
      fprintf(stderr, "kernel emu_prbs_gen_data returned %d at "
              "seed=0x%08x\n", kret, seed);
      return 1;
   }

   // Construct the reference frame using the same spec prbs.c implements:
   // [seed][length_words][flfsr(seed)][flfsr(flfsr(seed))]...
   uint32_t *u32buf = reinterpret_cast<uint32_t *>(ubuf.data());
   u32buf[0] = seed;
   u32buf[1] = static_cast<uint32_t>((size - 4u) / 4u);
   uint32_t val = seed;
   const size_t words = size / 4u;
   for (size_t w = 2; w < words; w++) {
      val = userspace_flfsr(val);
      u32buf[w] = val;
   }

   if (std::memcmp(kbuf.data(), ubuf.data(), size) != 0) {
      for (size_t i = 0; i + 4 <= size; i += 4) {
         const uint32_t *k = reinterpret_cast<const uint32_t *>(&kbuf[i]);
         const uint32_t *u = reinterpret_cast<const uint32_t *>(&ubuf[i]);
         if (*k != *u) {
            fprintf(stderr,
               "frame mismatch at seed=0x%08x word=%zu byte=%zu: "
               "kernel=0x%08x userspace=0x%08x\n",
               seed, i / 4, i, *k, *u);
            return 1;
         }
      }
      return 1;
   }
   printf("frame: %zu-byte frame agrees at seed=0x%08x\n", size, seed);

   // Library round-trip: PrbsData::processData regenerates the payload
   // from the seed in the frame with the library's own flfsr.  A fresh
   // instance has _sequence == 0, which skips the continuity check.
   PrbsData pd_rx;
   if (!pd_rx.processData(kbuf.data(), static_cast<uint32_t>(size))) {
      fprintf(stderr,
         "PrbsData::processData rejected the kernel-generated frame "
         "(seed=0x%08x)\n", seed);
      return 1;
   }
   printf("frame: PrbsData::processData accepts the kernel-generated "
          "frame (seed=0x%08x)\n", seed);

   // Kernel-round-trip: the same stateless verifier inside prbs.c
   // should accept the frame it just generated.  Catches any future
   // drift between gen_data and process_data in a single hop.
   const int rret = harness_emu_process(kbuf.data(), size);
   if (rret != 0) {
      fprintf(stderr,
         "emu_prbs_process_data rejected its own frame at seed=0x%08x "
         "(rc=%d)\n", seed, rret);
      return 1;
   }
   printf("frame: emu_prbs_process_data accepts its own frame "
          "(seed=0x%08x)\n", seed);
   return 0;
}

// 16-bit self-check: PrbsData::processData must accept the frames its own
// genData produces in 16-bit mode (slaclab/aes-stream-drivers#765).  The
// first frame (sequence 0) is all zeros, so several frames are needed.
static int check_prbsdata_16bit(size_t size) {
   PrbsData tx(16, 4, 1, 2, 4, 15);
   PrbsData rx(16, 4, 1, 2, 4, 15);
   std::vector<uint8_t> buf(size, 0);

   for (int i = 0; i < 8; i++) {
      tx.genData(buf.data(), static_cast<uint32_t>(size));
      if (!rx.processData(buf.data(), static_cast<uint32_t>(size))) {
         fprintf(stderr, "PrbsData 16-bit processData rejected its own "
                 "frame %d (size=%zu)\n", i, size);
         return 1;
      }
   }
   printf("frame: PrbsData 16-bit processData accepts its own frames\n");
   return 0;
}

int main(int /*argc*/, char ** /*argv*/) {
   const uint32_t primary_seed = 0xCAFEBABEu;
   const size_t   frame_size   = 4096;

   if (compare_flfsr_1M(primary_seed) != 0)
      return 1;

   if (compare_frame_against_prbsdata(frame_size) != 0)
      return 1;

   if (compare_frame_at_seed(primary_seed, frame_size) != 0)
      return 1;

   if (compare_frame_at_seed(0xDEADBEEFu, frame_size) != 0)
      return 1;

   // Regression: (int)(0xFFFFFFE9 + 1) == -22 == -EINVAL.  The generator
   // must report success here or gpu_engine's RX tick stalls on this
   // sequence (slaclab/aes-stream-drivers#384).
   if (compare_frame_at_seed(0xFFFFFFE9u, frame_size) != 0)
      return 1;

   if (check_prbsdata_16bit(frame_size) != 0)
      return 1;

   printf("ALL CROSS-VALIDATION CHECKS PASSED\n");
   return 0;
}
