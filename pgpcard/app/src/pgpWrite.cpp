/**
 *-----------------------------------------------------------------------------
 * Title      : PGP write utility
 * ----------------------------------------------------------------------------
 * Description:
 * Program to send data on a PGP lane/VC. Data is prbs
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
#include <fcntl.h>
#include <string.h>
#include <errno.h>
#include <stdlib.h>
#include <argp.h>
#include <PgpDriver.h>
#include <PrbsData.h>

const  char * argp_program_version = "pgpWrite 1.0";
const  char * argp_program_bug_address = "rherbst@slac.stanford.edu";

struct PrgArgs {
   const char * path;
   uint32_t     lane;
   uint32_t     vc;
   uint32_t     size;
   uint32_t     count;
   uint32_t     prbsDis;
   uint32_t     idxEn;
};

static struct PrgArgs DefArgs = { "/dev/pgpcard_0", 0, 0, 1000, 1, 0, 0 };

static char   args_doc[] = "lane vc";
static char   doc[]      = "   Lane and VC are passed as integers.";

static struct argp_option options[] = {
   { "path",    'p', "PATH",   0, "Path of pgpcard device to use. Default=/dev/pgpcard_0.", 0},
   { "prbsdis", 'd', 0,        0, "Disable PRBS generation.", 0},
   { "size",    's', "SIZE",   0, "Size of data to generate. Default=1000", 0},
   { "count",   'c', "COUNT",  0, "Number of frames to generate. Default=1", 0},
   { "indexen", 'i', 0,        0, "Use index based transmit buffers.", 0},
   {0}
};

error_t parseArgs(int key,  char *arg, struct argp_state *state) {
   struct PrgArgs *args = (struct PrgArgs *)state->input;

   switch (key) {
      case 'p': args->path = arg; break;
      case 'd': args->prbsDis = 1; break;
      case 's': args->size = strtol(arg, NULL, 10); break;
      case 'c': args->count = strtol(arg, NULL, 10); break;
      case 'i': args->idxEn = 1; break;
      case ARGP_KEY_ARG:
          switch (state->arg_num) {
             case 0: args->lane = strtol(arg, NULL, 10); break;
             case 1: args->vc   = strtol(arg, NULL, 10); break;
             default: argp_usage(state); break;
          }
          break;
      case ARGP_KEY_END:
          if (state->arg_num < 2) argp_usage(state);
          break;
      default: return ARGP_ERR_UNKNOWN; break;
   }
   return(0);
}

static struct argp argp = {options, parseArgs, args_doc, doc};

int main(int argc, char **argv) {
   int32_t       s;
   int32_t       ret;
   uint32_t      count;
   fd_set        fds;
   void *        txData;
   PrbsData      prbs(32, 4, 1, 2, 6, 31);
   void **       dmaBuffers;
   uint32_t      dmaSize;
   uint32_t      dmaCount;
   int32_t       dmaIndex;
   bool          prbValid;
   int           rc = 0;

   struct timeval timeout;
   struct PgpInfo info;
   struct PrgArgs args;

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

   if (((1 << args.lane) & info.laneMask) == 0) {
      printf("Invalid lane %i. Card laneMask = 0x%.2x\n", args.lane, info.laneMask);
      return(1);
   }

   if (args.idxEn) {
      if ((dmaBuffers = dmaMapDma(s, &dmaCount, &dmaSize)) == NULL) {
         printf("Failed to map dma buffers!\n");
         return(1);
      }
   } else {
      if ((txData = malloc(args.size)) == NULL) {
         printf("Failed to allocate txData!\n");
         return(1);
      }
   }

   prbValid = false;
   count    = 0;
   do {
      // Setup fds for select call
      FD_ZERO(&fds);
      FD_SET(s, &fds);

      // Setup select timeout for 1 second
      timeout.tv_sec = 2;
      timeout.tv_usec = 0;

      // Wait for Socket data ready
      ret = select(s+1, NULL, &fds, NULL, &timeout);
      if (ret <= 0) {
         printf("Write timeout\n");
      } else {
         if (args.idxEn) {
            dmaIndex = dmaGetIndex(s);
            if (dmaIndex < 0) continue;
            txData = dmaBuffers[dmaIndex];
         }

         // Gen data
         if (args.prbsDis == 0 && !prbValid) {
            prbs.genData(txData, args.size);
            prbValid = true;
         }

         // DMA Write
         if (args.idxEn) {
            ret = dmaWriteIndex(s, dmaIndex, args.size, 0, pgpSetDest(args.lane, args.vc));
         } else {
            ret = dmaWrite(s, txData, args.size, 0, pgpSetDest(args.lane, args.vc));
         }

         // The driver rejects a size that is not a multiple of 4 or a destination
         // outside the mask with -1; retrying the same write never succeeds
         if (ret < 0) {
            printf("Write error, ret=%i, size=%u, lane=%i, vc=%i\n", ret, args.size, args.lane, args.vc);
            if (args.idxEn) dmaRetIndex(s, dmaIndex);
            rc = 1;
            break;
         }

         if (ret > 0) {
            prbValid = false;
            count++;
            printf("Write ret=%i, Lane=%i, Vc=%i, count=%i\n", ret, args.lane, args.vc, count);
         }
      }
   } while (count < args.count);

   if (args.idxEn) {
      dmaUnMapDma(s, dmaBuffers);
   } else {
      free(txData);
   }

   close(s);
   return(rc);
}

