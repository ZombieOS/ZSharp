#ifndef ZSHARP_KERNEL_PACKAGE_H
#define ZSHARP_KERNEL_PACKAGE_H

int zsharp_kernel_emit_command(int argc, char **argv);
int zsharp_kernel_package_command(int argc, char **argv);
int zsharp_kernel_settings_command(int argc, char **argv);
int zsharp_kernel_dependencies_command(int argc, char **argv);
int zsharp_kernel_pack_command(int argc, char **argv);

#endif
