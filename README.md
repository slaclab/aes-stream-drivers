# aes-stream-drivers

Common repository for streaming kernel drivers (datadev, gpuDirect, Yocto, etc).

The PCIe drivers (datadev, pgpcard) support Linux 3.10 and newer. The RCE and Yocto kernel modules (rce_stream, rce_hp_buffers, rce_memmap, axistreamdma, aximemorymap) require Linux 5.0 or newer; that minimum was raised in the 8.0.0 release and patches for older kernels are not accepted.

See the **[full documentation](https://slaclab.github.io/aes-stream-drivers)** for build instructions, GPUDirect setup, Yocto integration, CI testing, and reference material.

[DOE Code Record](https://www.osti.gov/doecode/biblio/8043)
