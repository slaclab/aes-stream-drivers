/**
 *-----------------------------------------------------------------------------
 * Title      : PGP read utility
 * ----------------------------------------------------------------------------
 * Description:
 * This program will open up a pgp card port and attempt to read data.
 * ----------------------------------------------------------------------------
 * This file is part of the aes_stream_drivers package. It is subject to
 * the license terms in the LICENSE.txt file found in the top-level directory
 * of this distribution and at:
    * https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
 * No part of the aes_stream_drivers package, including this file, may be
 * copied, modified, propagated, or distributed except according to the terms
 * contained in the LICENSE.txt file.
 * ----------------------------------------------------------------------------
**/

#include <sys/types.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <argp.h>
#include <PgpDriver.h>
#include <PrbsData.h>

const  char * argp_program_version = "pgpRead 1.0";
const  char * argp_program_bug_address = "rherbst@slac.stanford.edu";

struct PrgArgs {
   const char * path;
   uint32_t     lane;
   uint32_t     prbsDis;
   uint32_t     idxEn;
};

static struct PrgArgs DefArgs = { "/dev/pgpcard_0", 0xFF, 0x0, 0x0 };

static char   args_doc[] = "";
static char   doc[]      = "";

static struct argp_option options[] = {
   { "path",    'p', "PATH",   0, "Path of pgpcard device to use. Default=/dev/pgpcard_0.", 0},
   { "lane",    'l', "MASK",   0, "Mask of lanes for read. 1 bit per lane in hex. i.e. 0xFF.", 0},
   { "prbsdis", 'd', 0,        0, "Disable PRBS checking.", 0},
   { "indexen", 'i', 0,        0, "Use index based receive buffers.", 0},
   {0}
};

error_t parseArgs(int key,  char *arg, struct argp_state *state) {
   struct PrgArgs *args = (struct PrgArgs *)state->input;

   switch (key) {
      case 'p': args->path = arg; break;
      case 'l': args->lane = strtol(arg, NULL, 16); break;
      case 'd': args->prbsDis = 1; break;
      case 'i': args->idxEn = 1; break;
      default: return ARGP_ERR_UNKNOWN; break;
   }
   return(0);
}

static struct argp argp = {options, parseArgs, args_doc, doc};

int main(int argc, char **argv) {
   int32_t       s;
   int32_t       ret;
   int32_t       count;
   fd_set        fds;
   void *        rxData;
   uint32_t      maxSize;
   uint32_t      rxLane;
   uint32_t      rxVc;
   uint32_t      rxDest;
   uint32_t      rxError;
   PrbsData      prbs(32, 4, 1, 2, 6, 31);
   bool          prbRes;
   void **       dmaBuffers;
   uint32_t      dmaSize;
   uint32_t      dmaCount;
   uint32_t      dmaIndex = 0;
   uint32_t      mask;
   uint32_t      lane;
   uint32_t      vc;

   struct PgpInfo info;
   struct PrgArgs args;

   struct timeval timeout;

   memcpy(&args, &DefArgs, sizeof(struct PrgArgs));
   argp_parse(&argp, argc, argv, 0, 0, &args);

   if ((s = open(args.path, O_RDWR)) <= 0) {
      printf("Error opening %s\n", args.path);
      return(1);
   }
   memset(&info, 0, sizeof(info));
   if (pgpGetInfo(s, &info) < 0) {
      printf("Failed to read card info from %s: %s\n", args.path, strerror(errno));
      close(s);
      return(1);
   }

   // dmaSetMask takes one bit per destination (dest = lane*4 + vc),
   // so expand the per-lane mask across every VC the card supports.
   mask = 0;
   for (lane = 0; lane < 8; lane++) {
      if (args.lane & info.laneMask & (1u << lane)) {
         for (vc = 0; vc < 4; vc++) {
            if (info.vcPerMask & (1u << vc)) mask |= 1u << (lane*4 + vc);
         }
      }
   }
   if (dmaSetMask(s, mask) != 0) {
      printf("Failed to set destination mask 0x%.8x (lane/vc already in use?)\n", mask);
      close(s);
      return(1);
   }

   maxSize = 1024*1024*2;

   if (args.idxEn) {
      if ((dmaBuffers = dmaMapDma(s, &dmaCount, &dmaSize)) == NULL) {
         printf("Failed to map dma buffers!\n");
         return(1);
      }
   } else {
      if ((rxData = malloc(maxSize)) == NULL) {
         printf("Failed to allocate rxData!\n");
         return(1);
      }
   }

   count  = 0;
   prbRes = 0;
   do {
      // Setup fds for select call
      FD_ZERO(&fds);
      FD_SET(s, &fds);

      // Setup select timeout for 1 second
      timeout.tv_sec = 2;
      timeout.tv_usec = 0;

      // Wait for Socket data ready
      ret = select(s+1, &fds, NULL, NULL, &timeout);
      if (ret <= 0) {
         printf("Read timeout\n");
      } else {
         // DMA Read
         if (args.idxEn) {
            ret = dmaReadIndex(s, &dmaIndex, NULL, &rxError, &rxDest);
            if (ret > 0) rxData = dmaBuffers[dmaIndex];
         } else {
            ret = dmaRead(s, rxData, maxSize, NULL, &rxError, &rxDest);
         }

         rxVc   = pgpGetVc(rxDest);
         rxLane = pgpGetLane(rxDest);

         if (ret > 0) {
            if (args.prbsDis == 0) prbRes = prbs.processData(rxData, ret);
            if (args.idxEn) dmaRetIndex(s, dmaIndex);

            count++;
            printf("Read ret=%i, Lane=%i, Vc=%i, error=%i, prbs=%i, count=%i\n", ret, rxLane, rxVc, rxError, prbRes, count);
         }
      }
   } while (1);

   if (args.idxEn) {
      dmaUnMapDma(s, dmaBuffers);
   } else {
      free(rxData);
   }

   close(s);
   return(0);
}

