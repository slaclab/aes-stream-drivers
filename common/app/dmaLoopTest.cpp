/**
 *-----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 *-----------------------------------------------------------------------------
 * Description:
 * Utility to rate test the DMA engine. This utility will create a set number of
 * write and read threads to emulate a number of read and write applications.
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
#include <linux/types.h>
#include <unistd.h>
#include <stdio.h>
#include <termios.h>
#include <fcntl.h>
#include <time.h>
#include <string.h>
#include <stdlib.h>
#include <inttypes.h>
#include <argp.h>
#include <pthread.h>
#include <iostream>
#include <cstdio>

#include <AxisDriver.h>
#include <PrbsData.h>

using std::cout;
using std::endl;

const  char * argp_program_version = "dmaLoopTest 1.0";
const  char * argp_program_bug_address = "rherbst@slac.stanford.edu";

#ifndef DEFAULT_AXI_DEVICE
#define DEFAULT_AXI_DEVICE "/dev/datadev_0"
#endif

struct PrgArgs {
   const char * path;
   const char * dest;
   uint32_t     prbsDis;
   uint32_t     size;
   uint32_t     idxEn;
   uint32_t     fuser;
   uint32_t     luser;
   uint32_t     pause;
   uint32_t     txDis;
};

static struct PrgArgs DefArgs = { DEFAULT_AXI_DEVICE, "0", 0, 10000, 0, 0x2, 0x0, 0, 0 };

static char   args_doc[] = "";
static char   doc[]      = "";

static struct argp_option options[] = {
   { "path",    'p', "PATH",   0, "Path of pgpcard device to use. Default=" DEFAULT_AXI_DEVICE ".", 0},
   { "dest",    'm', "LIST",   0, "Comma separated list of destinations.", 0},
   { "prbsdis", 'd', 0,        0, "Disable PRBS checking.", 0},
   { "size",    's', "SIZE",   0, "Size for transmitted frames.", 0},
   { "indexen", 'i', 0,        0, "Use index based receive buffers.", 0},
   { "fuser",   'f', "FUSER",  0, "Value for first user field in hex. Default=0x2", 0},
   { "luser",   'l', "LUSER",  0, "Value for last user field in hex. Default=0x0", 0},
   { "time",    't', "TIME",   0, "Pause time between writes in uSec. Default=0", 0},
   { "txdis",   'r', "FLAG",   0, "Disable transmit threads when non-zero. Default=0", 0},
   {0}
};

error_t parseArgs(int key,  char *arg, struct argp_state *state) {
   struct PrgArgs *args = (struct PrgArgs *)state->input;

   switch (key) {
      case 'p': args->path    = arg; break;
      case 'm': args->dest    = arg; break;
      case 's': args->size    = strtol(arg, NULL, 10); break;
      case 'd': args->prbsDis = 1; break;
      case 'i': args->idxEn   = 1; break;
      case 'f': args->fuser   = strtol(arg, NULL, 16); break;
      case 'l': args->luser   = strtol(arg, NULL, 16); break;
      case 't': args->pause   = strtol(arg, NULL, 10); break;
      case 'r': args->txDis   = strtol(arg, NULL, 10); break;
      default: return ARGP_ERR_UNKNOWN; break;
   }
   return(0);
}

static struct argp argp = {options, parseArgs, args_doc, doc};

class RunData {
   public:
      const char * dev;
      uint32_t     size;
      uint32_t     dest;
      uint32_t     fuser;
      uint32_t     luser;
      uint32_t     count;
      uint64_t     total;
      uint32_t     prbErr;
      uint32_t     pause;
      char         id[10];
      bool         idxEn;
      bool         enable;
      bool         prbEn;
      bool         running;
};

void *runWrite(void *t) {
   fd_set          fds;
   struct timeval  timeout = {};
   ssize_t         ret = 0;
   void *          data = NULL;
   int32_t         fd = 0;
   PrbsData        prbs(32, 4, 1, 2, 6, 31);
   void **         dmaBuffers = NULL;
   uint32_t        dmaSize = 0;
   uint32_t        dmaCount = 0;
   int32_t         dmaIndex = 0;
   bool            prbValid = false;

   RunData *txData = (RunData *)t;

   if ((fd = open(txData->dev, O_RDWR)) < 0) {
      printf("Error opening device\n");
      txData->running = false;
      return(NULL);
   }

   if ( txData->idxEn ) {
      if ((dmaBuffers = dmaMapDma(fd, &dmaCount, &dmaSize)) == NULL) {
         printf("Write failed to map dma buffer\n");
         txData->running = false;
         return(NULL);
      }
   } else {
      if ((data = malloc(txData->size)) == NULL) {
         printf("Write failed to allocate buffer\n");
         txData->running = false;
         return(NULL);
      }
   }

   usleep(1000000+100*(txData->dest));
   printf("Starting write thread. Dest=%i, Size=%i\n", txData->dest, txData->size);


   while (txData->enable) {
      // Setup fds for select call
      FD_ZERO(&fds);
      FD_SET(fd, &fds);

      // Wait for write ready
      timeout.tv_sec = 0;
      timeout.tv_usec = 100;
      ret = select(fd+1, NULL, &fds, NULL, &timeout);
      if ( ret != 0 ) {
         if ( txData->idxEn ) {
            dmaIndex = dmaGetIndex(fd);
            if ( dmaIndex < 0 ) continue;
            data = dmaBuffers[dmaIndex];
         }

         // Gen data
         if ( txData->prbEn && !prbValid ) {
            prbs.genData(data, txData->size);
            prbValid = true;
         }

         if ( txData->idxEn ) {
            ret = dmaWriteIndex(fd, dmaIndex, txData->size, axisSetFlags(txData->fuser, txData->luser, 0), txData->dest);
         } else {
            ret = dmaWrite(fd, data, txData->size, axisSetFlags(txData->fuser, txData->luser, 0), txData->dest);
         }

         if ( ret < 0 ) {
            printf("Write Error at count %u. Dest=%i\n", txData->count, txData->dest);
            break;
         } else if ( ret > 0 ) {
            txData->count++;
            txData->total += ret;
            prbValid = false;
            if ( txData->pause > 0 ) usleep(txData->pause);
         }
      }
   }

   if ( txData->idxEn ) {
       dmaUnMapDma(fd, dmaBuffers);
   } else {
       free(data);
   }
   close(fd);

   txData->running = false;

   printf("Write thread stopped!. Dest=%i\n", txData->dest);

   pthread_exit(NULL);
   return(NULL);
}

void *runRead(void *t) {
   fd_set          fds;
   struct timeval  timeout = {};
   ssize_t         ret = 0;
   void *          data = NULL;
   uint32_t        maxSize = 0;
   uint32_t        rxDest = 0;
   uint32_t        rxFuser = 0;
   uint32_t        rxLuser = 0;
   uint32_t        rxFlags = 0;
   int32_t         fd;
   void **         dmaBuffers = NULL;
   uint32_t        dmaSize = 0;
   uint32_t        dmaCount = 0;
   uint32_t        dmaIndex = 0;
   bool            idxEn = 0;
   uint8_t         mask[DMA_MASK_SIZE] = {};

   PrbsData        prbs(32, 4, 1, 2, 6, 31);

   RunData *rxData = (RunData *)t;

   maxSize = rxData->size*2;
   idxEn   = rxData->idxEn;

   if ( (fd = open(rxData->dev, O_RDWR)) < 0 ) {
      printf("Error opening device\n");
      rxData->running = false;
      return NULL;
   }

   if ( rxData->idxEn ) {
      if ((dmaBuffers = dmaMapDma(fd, &dmaCount, &dmaSize)) == NULL) {
         printf("Read failed to map dma buffer\n");
         rxData->running = false;
         return(NULL);
      }
   } else {
      if ((data = malloc(maxSize)) == NULL) {
         printf("Read failed to allocate buffer\n");
         rxData->running = false;
         return(NULL);
      }
   }

   dmaInitMaskBytes(mask);
   dmaAddMaskBytes(mask, rxData->dest);
   usleep(100*rxData->dest);

   if ( dmaSetMaskBytes(fd, mask) != 0 ) {
      printf("Error setting mask. Dest=%i\n", rxData->dest);
      if (rxData->idxEn)
         dmaUnMapDma(fd, dmaBuffers);
      else
         free(data);
      rxData->running = false;
      close(fd);
      return NULL;
   }

   printf("Starting read thread.  Dest=%i, Size=%i\n", rxData->dest, rxData->size);

   while (rxData->enable) {
      // Setup fds for select call
      FD_ZERO(&fds);
      FD_SET(fd, &fds);

      // Wait for read ready
      timeout.tv_sec = 0;
      timeout.tv_usec = 100;
      ret = select(fd+1, &fds, NULL, NULL, &timeout);
      if ( ret != 0 ) {
         if ( idxEn ) {
            ret = dmaReadIndex(fd, &dmaIndex, &rxFlags, NULL, &rxDest);
            data = dmaBuffers[dmaIndex];
         } else {
            ret = dmaRead(fd, data, maxSize, &rxFlags, NULL, &rxDest);
         }

         rxFuser = axisGetFuser(rxFlags);
         rxLuser = axisGetLuser(rxFlags);

         // dmaRead returns -1 when the frame did not fit in maxSize (or read()
         // failed); that is not a frame, so do not hand it to the PRBS checker
         if ( ret < 0 ) {
            printf("Read Error. Dest=%i, Ret=%li\n", rxData->dest, ret);
            break;
         }

         if ( ret > 0 ) {
            //  data
            if ( (rxData->prbEn) && (!prbs.processData(data, ret)) ) {
               rxData->prbErr++;
               printf("Prbs mismatch. count=%u, dest=%i, index=%i\n", rxData->count, rxData->dest, dmaIndex);
            }
            if ( idxEn ) dmaRetIndex(fd, dmaIndex);

            // Stop on size mismatch or frame errors
            if (ret != (int)rxData->size || rxDest != rxData->dest || rxData->fuser != rxFuser || rxData->luser != rxLuser) {
               printf("Read Error. Dest=%i, ExpDest=%i, Ret=%li, Exp=%i, Fuser=0x%.2x, Luser=0x%.2x\n",
                     rxDest, rxData->dest, ret, rxData->size, rxFuser, rxLuser);
               break;
            } else {
               rxData->count++;
               rxData->total += ret;
            }
         }
      }
   }

   if ( idxEn ) {
       dmaUnMapDma(fd, dmaBuffers);
   } else {
       free(data);
   }

   close(fd);
   rxData->running = false;

   printf("Read thread stopped!.  Dest=%i\n", rxData->dest);

   pthread_exit(NULL);
   return(NULL);
}

int main(int argc, char **argv) {
   RunData     * txData[DMA_MASK_SIZE] = {};
   RunData     * rxData[DMA_MASK_SIZE] = {};
   pthread_t     txThread[DMA_MASK_SIZE] = {};
   pthread_t     rxThread[DMA_MASK_SIZE] = {};
   uint          x;
   time_t        c_tme;
   time_t        l_tme;
   uint          dCount;
   uint          lastRx[DMA_MASK_SIZE] = {};
   uint          lastTx[DMA_MASK_SIZE] = {};
   double        totRxRate = 0, totTxRate = 0;
   uint64_t      totRx;
   uint64_t      totRxFreq;
   uint64_t      totTx;
   uint64_t      totPrb;
   double        rxRate;
   bool          runEn;
   bool          allDone;
   char          tBuff[100];
   char *        tok;

   struct PrgArgs args;

   memcpy(&args, &DefArgs, sizeof(struct PrgArgs));
   argp_parse(&argp, argc, argv, 0, 0, &args);

   // Line-buffer stdout so a timeout-killed run (the test scripts redirect it to
   // a file and SIGTERM the process) keeps every completed stats line and
   // mismatch report instead of losing the block still in the stdio buffer
   setvbuf(stdout, NULL, _IOLBF, 0);

   // Generating endpoints
   dCount = 0;

   strncpy(tBuff, args.dest, sizeof(tBuff) - 1);
   tBuff[sizeof(tBuff) - 1] = 0;
   tok = strtok(tBuff, ",");
   while ( tok != NULL ) {
      x = strtoul(tok, NULL, 10);
      printf("Creating loop for dest %i\n", x);
      rxData[dCount] = new RunData;
      txData[dCount] = new RunData;

      memset(rxData[dCount], 0, sizeof(RunData));

      rxData[dCount]->enable  = true;
      rxData[dCount]->running = true;
      rxData[dCount]->dest    = x;
      rxData[dCount]->fuser   = args.fuser;
      rxData[dCount]->luser   = args.luser;
      rxData[dCount]->size    = (args.size + (x*4));  // (lane * 4 + vc) * 4
      rxData[dCount]->dev     = args.path;
      rxData[dCount]->idxEn   = args.idxEn;
      rxData[dCount]->prbEn   = !args.prbsDis;
      rxData[dCount]->pause   = args.pause;

      sprintf(rxData[dCount]->id, "%i", x);//NOLINT
      memcpy(txData[dCount], rxData[dCount], sizeof(RunData));

      if ( pthread_create(&rxThread[dCount], NULL, runRead, rxData[dCount]) ) {
         printf("Error creating read thread\n");
         exit(2);
         return(2);
      }

      if ( args.txDis == 0 ) {
         if ( pthread_create(&txThread[dCount], NULL, runWrite, txData[dCount]) ) {
            printf("Error creating write thread\n");
            exit(2);
            return(2);
         }
      } else {
         txData[dCount]->running = false;
         txData[dCount]->enable  = false;
      }
      dCount++;
      tok = strtok(NULL, ",");
   }
   time(&c_tme);
   time(&l_tme);

   usleep(15000);
   runEn = true;
   allDone = false;
   while (!allDone) {
      sleep(1);

      // Check for stopped threads
      allDone = true;
      for (x=0; x < dCount; x++) {
         if ( args.txDis == 0 ) {
            if ( txData[x]->running == false ) {
                runEn = false;
            } else {
                allDone = false;
            }
         }
         if ( rxData[x]->running == false ) {
             runEn = false;
         } else {
             allDone = false;
         }
      }
      if ( runEn == false ) {
         for (x=0; x < dCount; x++) {
            txData[x]->enable = 0;
            rxData[x]->enable = 0;
         }
      }

      time(&c_tme);
      printf("\n\n");

      printf("   Dest:");
      for (x=0; x < dCount; x++) printf(" %15s", txData[x]->id);
      printf("\nTxCount:");
      for (x=0; x < dCount; x++) printf(" %15u", txData[x]->count);
      printf("\n TxFreq:");
      for (x=0; x < dCount; x++) printf(" %15u (%.2f kHz)", txData[x]->count-lastTx[x], (txData[x]->count-lastTx[x]) / 1000.);
      printf("\nTxBytes:");
      for (x=0; x < dCount; x++) printf(" %15" PRIu64 " (%.2f MB)", txData[x]->total, txData[x]->total / 1000000.);
      printf("\n TxRate:");

      totTx = 0;
      totTxRate = 0;
      for (x=0; x < dCount; x++) {
         double rate = ((double)(txData[x]->count-lastTx[x]) * (double)txData[x]->size) / (double)(c_tme-l_tme);
         printf(" %15e (%.2f MB/s)", rate, rate / 1000000);
         lastTx[x] = txData[x]->count;
         totTx    += txData[x]->count;
         totTxRate += rate;
      }
      printf("\n");

      printf("RxCount:");
      for (x=0; x < dCount; x++) printf(" %15u", rxData[x]->count);
      printf("\n RxFreq:");
      for (x=0; x < dCount; x++) printf(" %15u (%.2f kHz)", rxData[x]->count-lastRx[x], (rxData[x]->count-lastRx[x]) / 1000.);
      printf("\nRxBytes:");
      for (x=0; x < dCount; x++) printf(" %15" PRIu64 " (%.2f MB)", rxData[x]->total, rxData[x]->total / 1000000.);

      if ( !args.prbsDis ) {
         printf("\n PrbErr:");
         for (x=0; x < dCount; x++) printf(" %15u", rxData[x]->prbErr);
      }
      printf("\n RxRate:");

      totRxFreq = 0;
      totRxRate = 0;
      totRx     = 0;
      totPrb    = 0;
      for (x=0; x < dCount; x++) {
         rxRate = ((double)(rxData[x]->count-lastRx[x]) * (double)rxData[x]->size) / (double)(c_tme-l_tme);
         printf(" %15e (%.2f MB/s)", rxRate, rxRate / 1000000);
         totRxFreq += (rxData[x]->count-lastRx[x]);
         lastRx[x] = rxData[x]->count;
         totRx     += rxData[x]->count;
         totPrb    += rxData[x]->prbErr;
         totRxRate += rxRate;
      }
      printf("\n");
      printf("  TotTx: %15" PRIu64 "\n", totTx);
      printf("  TotRx: %15" PRIu64 "\n", totRx);
      printf("TotFreq: %15.3f kHz\n", totRxFreq / 1000.);
      if ( !args.prbsDis ) printf(" PrbErr: %15" PRIu64 "\n", totPrb);
      printf("TotRate: %15e (%.2f MB/s)\n", totRxRate + totTxRate, (totRxRate + totTxRate) / 1000000.);
      l_tme = c_tme;
   }

   printf("\nMain thread stopped!.\n");

   // Wait for thread to stop
   for (x=0; x < dCount; x++) {
      if ( args.txDis == 0 ) pthread_join(txThread[x], NULL);
      pthread_join(rxThread[x], NULL);
   }

   for (x=0; x < dCount; x++) {
      delete txData[x];
      delete rxData[x];
   }

   return(0);
}
