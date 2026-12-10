/**
 *-----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 *-----------------------------------------------------------------------------
 * Description:
 * This program will open up a AXIS DMA port and attempt to read data.
 * ----------------------------------------------------------------------------
 * This file is part of the aes_stream_drivers package. It is subject to
 * the license terms in the LICENSE.txt file found in the top-level directory
 * of this distribution and at:
 *    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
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
#include <inttypes.h>
#include <iostream>
#include <cstdio>

#include <AxisDriver.h>
#include <PrbsData.h>
#include <AppUtils.h>

#ifndef DEFAULT_AXI_DEVICE
#define DEFAULT_AXI_DEVICE "/dev/datadev_0"
#endif

using std::cout;
using std::endl;

static int please_exit;

const  char * argp_program_version = "dmaRead 1.0";
const  char * argp_program_bug_address = "rherbst@slac.stanford.edu";

struct PrgArgs {
   const char * path;
   const char * dest;
   uint32_t     prbsEn;
   uint32_t     idxEn;
   uint32_t     rawEn;
   bool         dumpHdr;
   bool         verbose;
   bool         wait;
   int64_t      count;
};

static struct PrgArgs DefArgs = { DEFAULT_AXI_DEVICE, NULL, 0, 0x0, 0, false, false, false, -1 };

static char   args_doc[] = "";
static char   doc[]      = "";

static struct argp_option options[] = {
   { "path",    'p', "PATH",   0, "Path of pgpcard device to use. Default=" DEFAULT_AXI_DEVICE ".", 0},
   { "dest",    'm', "LIST",   0, "Comma separated list of destinations.", 0},
   { "prbsen",  'e', 0,        0, "Enable PRBS checking.", 0},
   { "indexen", 'i', 0,        0, "Use index based receive buffers.", 0},
   { "rawEn",   'r', "COUNT",  0, "Show raw data up to count.", 0},
   { "dumpHdr", 'b', 0,        0, "Decode and dump transaction header.", 0},
   { "verbose", 'v', 0,        0, "Enable verbose printing.", 0},
   { "wait",    'w', 0,        0, "Wait for data to be ready with select().", 0},
   { "count",   'c', "COUNT",  0, "Number of events to receive before exiting. -1 for infinite", 0},
   {0}
};

error_t parseArgs(int key,  char *arg, struct argp_state *state) {
   struct PrgArgs *args = (struct PrgArgs *)state->input;

   switch (key) {
      case 'p': args->path = arg; break;
      case 'm': args->dest = arg; break;
      case 'e': args->prbsEn = 1; break;
      case 'i': args->idxEn = 1; break;
      case 'r': args->rawEn = strtol(arg, NULL, 10); break;
      case 'b': args->dumpHdr = true; break;
      case 'v': args->verbose = true; break;
      case 'w': args->wait = true; break;
      case 'c': args->count = strtol(arg, NULL, 10); break;
      default: return ARGP_ERR_UNKNOWN; break;
   }
   return(0);
}

static struct argp argp = {options, parseArgs, args_doc, doc};

extern "C" void sigintHandler(int sig) {
   please_exit = 1;
}

int main(int argc, char **argv) {
   uint8_t       mask[DMA_MASK_SIZE];
   int32_t       s;
   ssize_t       ret;
   int64_t       count;
   fd_set        fds;
   void *        rxData = NULL;
   uint32_t      maxSize;
   uint32_t      rxDest = 0;
   uint32_t      rxFlags = 0;
   uint32_t      rxError = 0;
   PrbsData      prbs(32, 4, 1, 2, 6, 31);
   bool          prbRes;
   void **       dmaBuffers = NULL;
   uint32_t      dmaSize;
   uint32_t      dmaCount = 1;
   uint32_t      x;
   uint64_t      totalBytes = 0;
   char *        tok;
   char          tBuff[100] = {};
   double        lastUpdate = curTime();

   struct PrgArgs args = DefArgs;

   struct timeval timeout;

   argp_parse(&argp, argc, argv, 0, 0, &args);

   if ((s = open(args.path, O_RDWR)) < 0) {
      printf("Error opening %s\n", args.path);
      return 1;
   }

   dmaInitMaskBytes(mask);
   if (args.dest == NULL) {
      memset(mask, 0xFF, DMA_MASK_SIZE);
   } else {
      strncpy(tBuff, args.dest, sizeof(tBuff)-1);
      tok = strtok(tBuff, ",");
      while ( tok != NULL ) {
         x = strtoul(tok, NULL, 10);
         dmaAddMaskBytes(mask, x);
         printf("Adding destination %i\n", x);
         tok = strtok(NULL, ",");
      }
   }
   if (dmaSetMaskBytes(s, mask) != 0) {
      printf("Failed to set destination mask!\n");
      close(s);
      return 1;
   }
   maxSize = 1024*1024*2;

   if (args.idxEn) {
      if ( (dmaBuffers = dmaMapDma(s, &dmaCount, &dmaSize)) == NULL ) {
         printf("Failed to map dma buffers!\n");
         return 1;
      }
      if (args.verbose) {
         printf("Mapped %u buffers of %u bytes (%.2f MB total)\n",
            dmaCount, dmaSize, double(dmaCount * dmaSize) / 1e6);
      }
   } else {
      if ((rxData = malloc(maxSize)) == NULL) {
         printf("Failed to allocate rxData!\n");
         return 1;
      }
   }

   // Register a signal handler to intercept SIGINT, so we can print final results
   signal(SIGINT, sigintHandler);

   double startTime = curTime();

   uint32_t* indexes = new uint32_t[dmaCount];
   uint32_t* flags = new uint32_t[dmaCount];
   uint32_t* errors = new uint32_t[dmaCount];
   uint32_t* dests = new uint32_t[dmaCount];
   int32_t* rets = new int32_t[dmaCount];

   count  = 0;
   prbRes = 0;
   do {
      memset(rets, 0, sizeof(int32_t) * dmaCount);

      // Wait for data to be ready if requested
      if (args.wait) {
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
            continue;
         }
      }

      // DMA Read. Clear errno first: when the driver rejects a frame (e.g. user
      // buffer too small) the read() syscall itself succeeds and returns -1 with
      // the cause in the DMA error word, so a stale errno must not be reported.
      errno = 0;
      if (args.idxEn) {
         // Request no more frames than -c still wants (at least one), otherwise a
         // whole batch of up to dmaCount frames is consumed before count is checked
         uint32_t want = dmaCount;
         if (args.count != -1 && args.count - count < (int64_t)want)
            want = (args.count - count > 0) ? (uint32_t)(args.count - count) : 1;
         ret = dmaReadBulkIndex(s, want, rets, indexes, flags, errors, dests);
         // A failed read() leaves rets[] zeroed; surface it the way the pointer path does
         if (ret < 0) {
            rets[0] = int32_t(ret);
            errors[0] = 0;
         }
      } else {
         ret = dmaRead(s, rxData, maxSize, &rxFlags, &rxError, &rxDest);
         rets[0] = int32_t(ret);
      }

      for (uint32_t i = 0; i < dmaCount; ++i) {
         if (rets[i] <= 0) {
            if (rets[i] < 0)
               printf("Read failed: %s (errno=%d, dma error=0x%x)\n",
                      strerror(errno), errno, args.idxEn ? errors[i] : rxError);
            break;
         }

         if (args.idxEn) {
            rxData = dmaBuffers[indexes[i]];
            rxFlags = flags[i];
            rxDest = dests[i];
         }

         count++;
         totalBytes += rets[i];

         // Dump data for debugging purposes
         if (args.rawEn) {
            printf("Raw Data: ");
            dumpBytes(rxData, MIN((int32_t)args.rawEn, rets[i]));
         }

         // Validate PBRS data
         if (args.prbsEn) {
            prbRes = prbs.processData(rxData, rets[i]);
         }

         // Dump header if requested
         if (args.dumpHdr) {
            printf("Read ret=%li, Dest=%i, Fuser=0x%.2x, Luser=0x%.2x, prbs=%i, size=%d\n",
               ret, rxDest, axisGetFuser(rxFlags), axisGetLuser(rxFlags), prbRes, rets[i]);
         }
      }

      // Return only the indexes this read actually filled. Entries past ret are
      // uninitialized or stale; the first one the driver cannot match returns
      // -EINVAL before retRxBuffer() runs, leaking every RX buffer in the batch.
      if (args.idxEn && ret > 0)
         dmaRetIndexes(s, ret, indexes);

      // Print updates every so often
      if (count % 2048 == 0 && curTime() - lastUpdate > 2.5) {
         double cur = curTime();
         printResults("Rx", count, totalBytes, cur - startTime);
         lastUpdate = cur;
      }
   } while ((args.count == -1 || count < args.count) && !please_exit);

   double elapsed = curTime() - startTime;

   // Print final results
   printResults("Rx", count, totalBytes, elapsed);

   delete [] indexes;
   delete [] errors;
   delete [] flags;
   delete [] dests;
   delete [] rets;

   if (args.idxEn) {
      dmaUnMapDma(s, dmaBuffers);
   } else {
      free(rxData);
   }

   close(s);
   return 0;
}
