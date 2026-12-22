// SPDX-License-Identifier: GPL-3.0-or-later
// The program of the Android test host: everything else is in libmacadamia_cpu.so (host.cpp).
extern "C" int macadamia_test_main(int argc, char** argv);
int main(int argc, char** argv) { return macadamia_test_main(argc, argv); }
