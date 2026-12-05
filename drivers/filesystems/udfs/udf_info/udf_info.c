////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*
        Module name:

   udf_info.cpp

        Abstract:

   This file contains filesystem-specific routines

*/

#include "udf.h"

#define UDF_BUG_CHECK_ID UDF_FILE_UDF_INFO

static const uint16 CrcTable[256] =
    {0x0000U, 0x1021U, 0x2042U, 0x3063U, 0x4084U, 0x50a5U, 0x60c6U, 0x70e7U, 0x8108U, 0x9129U,
     0xa14aU, 0xb16bU, 0xc18cU, 0xd1adU, 0xe1ceU, 0xf1efU, 0x1231U, 0x0210U, 0x3273U, 0x2252U,
     0x52b5U, 0x4294U, 0x72f7U, 0x62d6U, 0x9339U, 0x8318U, 0xb37bU, 0xa35aU, 0xd3bdU, 0xc39cU,
     0xf3ffU, 0xe3deU, 0x2462U, 0x3443U, 0x0420U, 0x1401U, 0x64e6U, 0x74c7U, 0x44a4U, 0x5485U,
     0xa56aU, 0xb54bU, 0x8528U, 0x9509U, 0xe5eeU, 0xf5cfU, 0xc5acU, 0xd58dU, 0x3653U, 0x2672U,
     0x1611U, 0x0630U, 0x76d7U, 0x66f6U, 0x5695U, 0x46b4U, 0xb75bU, 0xa77aU, 0x9719U, 0x8738U,
     0xf7dfU, 0xe7feU, 0xd79dU, 0xc7bcU, 0x48c4U, 0x58e5U, 0x6886U, 0x78a7U, 0x0840U, 0x1861U,
     0x2802U, 0x3823U, 0xc9ccU, 0xd9edU, 0xe98eU, 0xf9afU, 0x8948U, 0x9969U, 0xa90aU, 0xb92bU,
     0x5af5U, 0x4ad4U, 0x7ab7U, 0x6a96U, 0x1a71U, 0x0a50U, 0x3a33U, 0x2a12U, 0xdbfdU, 0xcbdcU,
     0xfbbfU, 0xeb9eU, 0x9b79U, 0x8b58U, 0xbb3bU, 0xab1aU, 0x6ca6U, 0x7c87U, 0x4ce4U, 0x5cc5U,
     0x2c22U, 0x3c03U, 0x0c60U, 0x1c41U, 0xedaeU, 0xfd8fU, 0xcdecU, 0xddcdU, 0xad2aU, 0xbd0bU,
     0x8d68U, 0x9d49U, 0x7e97U, 0x6eb6U, 0x5ed5U, 0x4ef4U, 0x3e13U, 0x2e32U, 0x1e51U, 0x0e70U,
     0xff9fU, 0xefbeU, 0xdfddU, 0xcffcU, 0xbf1bU, 0xaf3aU, 0x9f59U, 0x8f78U, 0x9188U, 0x81a9U,
     0xb1caU, 0xa1ebU, 0xd10cU, 0xc12dU, 0xf14eU, 0xe16fU, 0x1080U, 0x00a1U, 0x30c2U, 0x20e3U,
     0x5004U, 0x4025U, 0x7046U, 0x6067U, 0x83b9U, 0x9398U, 0xa3fbU, 0xb3daU, 0xc33dU, 0xd31cU,
     0xe37fU, 0xf35eU, 0x02b1U, 0x1290U, 0x22f3U, 0x32d2U, 0x4235U, 0x5214U, 0x6277U, 0x7256U,
     0xb5eaU, 0xa5cbU, 0x95a8U, 0x8589U, 0xf56eU, 0xe54fU, 0xd52cU, 0xc50dU, 0x34e2U, 0x24c3U,
     0x14a0U, 0x0481U, 0x7466U, 0x6447U, 0x5424U, 0x4405U, 0xa7dbU, 0xb7faU, 0x8799U, 0x97b8U,
     0xe75fU, 0xf77eU, 0xc71dU, 0xd73cU, 0x26d3U, 0x36f2U, 0x0691U, 0x16b0U, 0x6657U, 0x7676U,
     0x4615U, 0x5634U, 0xd94cU, 0xc96dU, 0xf90eU, 0xe92fU, 0x99c8U, 0x89e9U, 0xb98aU, 0xa9abU,
     0x5844U, 0x4865U, 0x7806U, 0x6827U, 0x18c0U, 0x08e1U, 0x3882U, 0x28a3U, 0xcb7dU, 0xdb5cU,
     0xeb3fU, 0xfb1eU, 0x8bf9U, 0x9bd8U, 0xabbbU, 0xbb9aU, 0x4a75U, 0x5a54U, 0x6a37U, 0x7a16U,
     0x0af1U, 0x1ad0U, 0x2ab3U, 0x3a92U, 0xfd2eU, 0xed0fU, 0xdd6cU, 0xcd4dU, 0xbdaaU, 0xad8bU,
     0x9de8U, 0x8dc9U, 0x7c26U, 0x6c07U, 0x5c64U, 0x4c45U, 0x3ca2U, 0x2c83U, 0x1ce0U, 0x0cc1U,
     0xef1fU, 0xff3eU, 0xcf5dU, 0xdf7cU, 0xaf9bU, 0xbfbaU, 0x8fd9U, 0x9ff8U, 0x6e17U, 0x7e36U,
     0x4e55U, 0x5e74U, 0x2e93U, 0x3eb2U, 0x0ed1U, 0x1ef0U};

/* Slicing-by-four tables for the UDF CRC-16 polynomial. */
static const uint16 CrcTable4[3][256] = {
    {
        0x0000U, 0x76b4U, 0xed68U, 0x9bdcU, 0xcaf1U, 0xbc45U, 0x2799U, 0x512dU,
        0x85c3U, 0xf377U, 0x68abU, 0x1e1fU, 0x4f32U, 0x3986U, 0xa25aU, 0xd4eeU,
        0x1ba7U, 0x6d13U, 0xf6cfU, 0x807bU, 0xd156U, 0xa7e2U, 0x3c3eU, 0x4a8aU,
        0x9e64U, 0xe8d0U, 0x730cU, 0x05b8U, 0x5495U, 0x2221U, 0xb9fdU, 0xcf49U,
        0x374eU, 0x41faU, 0xda26U, 0xac92U, 0xfdbfU, 0x8b0bU, 0x10d7U, 0x6663U,
        0xb28dU, 0xc439U, 0x5fe5U, 0x2951U, 0x787cU, 0x0ec8U, 0x9514U, 0xe3a0U,
        0x2ce9U, 0x5a5dU, 0xc181U, 0xb735U, 0xe618U, 0x90acU, 0x0b70U, 0x7dc4U,
        0xa92aU, 0xdf9eU, 0x4442U, 0x32f6U, 0x63dbU, 0x156fU, 0x8eb3U, 0xf807U,
        0x6e9cU, 0x1828U, 0x83f4U, 0xf540U, 0xa46dU, 0xd2d9U, 0x4905U, 0x3fb1U,
        0xeb5fU, 0x9debU, 0x0637U, 0x7083U, 0x21aeU, 0x571aU, 0xccc6U, 0xba72U,
        0x753bU, 0x038fU, 0x9853U, 0xeee7U, 0xbfcaU, 0xc97eU, 0x52a2U, 0x2416U,
        0xf0f8U, 0x864cU, 0x1d90U, 0x6b24U, 0x3a09U, 0x4cbdU, 0xd761U, 0xa1d5U,
        0x59d2U, 0x2f66U, 0xb4baU, 0xc20eU, 0x9323U, 0xe597U, 0x7e4bU, 0x08ffU,
        0xdc11U, 0xaaa5U, 0x3179U, 0x47cdU, 0x16e0U, 0x6054U, 0xfb88U, 0x8d3cU,
        0x4275U, 0x34c1U, 0xaf1dU, 0xd9a9U, 0x8884U, 0xfe30U, 0x65ecU, 0x1358U,
        0xc7b6U, 0xb102U, 0x2adeU, 0x5c6aU, 0x0d47U, 0x7bf3U, 0xe02fU, 0x969bU,
        0xdd38U, 0xab8cU, 0x3050U, 0x46e4U, 0x17c9U, 0x617dU, 0xfaa1U, 0x8c15U,
        0x58fbU, 0x2e4fU, 0xb593U, 0xc327U, 0x920aU, 0xe4beU, 0x7f62U, 0x09d6U,
        0xc69fU, 0xb02bU, 0x2bf7U, 0x5d43U, 0x0c6eU, 0x7adaU, 0xe106U, 0x97b2U,
        0x435cU, 0x35e8U, 0xae34U, 0xd880U, 0x89adU, 0xff19U, 0x64c5U, 0x1271U,
        0xea76U, 0x9cc2U, 0x071eU, 0x71aaU, 0x2087U, 0x5633U, 0xcdefU, 0xbb5bU,
        0x6fb5U, 0x1901U, 0x82ddU, 0xf469U, 0xa544U, 0xd3f0U, 0x482cU, 0x3e98U,
        0xf1d1U, 0x8765U, 0x1cb9U, 0x6a0dU, 0x3b20U, 0x4d94U, 0xd648U, 0xa0fcU,
        0x7412U, 0x02a6U, 0x997aU, 0xefceU, 0xbee3U, 0xc857U, 0x538bU, 0x253fU,
        0xb3a4U, 0xc510U, 0x5eccU, 0x2878U, 0x7955U, 0x0fe1U, 0x943dU, 0xe289U,
        0x3667U, 0x40d3U, 0xdb0fU, 0xadbbU, 0xfc96U, 0x8a22U, 0x11feU, 0x674aU,
        0xa803U, 0xdeb7U, 0x456bU, 0x33dfU, 0x62f2U, 0x1446U, 0x8f9aU, 0xf92eU,
        0x2dc0U, 0x5b74U, 0xc0a8U, 0xb61cU, 0xe731U, 0x9185U, 0x0a59U, 0x7cedU,
        0x84eaU, 0xf25eU, 0x6982U, 0x1f36U, 0x4e1bU, 0x38afU, 0xa373U, 0xd5c7U,
        0x0129U, 0x779dU, 0xec41U, 0x9af5U, 0xcbd8U, 0xbd6cU, 0x26b0U, 0x5004U,
        0x9f4dU, 0xe9f9U, 0x7225U, 0x0491U, 0x55bcU, 0x2308U, 0xb8d4U, 0xce60U,
        0x1a8eU, 0x6c3aU, 0xf7e6U, 0x8152U, 0xd07fU, 0xa6cbU, 0x3d17U, 0x4ba3U
    },
    {
        0x0000U, 0x3730U, 0x6e60U, 0x5950U, 0xdcc0U, 0xebf0U, 0xb2a0U, 0x8590U,
        0xa9a1U, 0x9e91U, 0xc7c1U, 0xf0f1U, 0x7561U, 0x4251U, 0x1b01U, 0x2c31U,
        0x4363U, 0x7453U, 0x2d03U, 0x1a33U, 0x9fa3U, 0xa893U, 0xf1c3U, 0xc6f3U,
        0xeac2U, 0xddf2U, 0x84a2U, 0xb392U, 0x3602U, 0x0132U, 0x5862U, 0x6f52U,
        0x86c6U, 0xb1f6U, 0xe8a6U, 0xdf96U, 0x5a06U, 0x6d36U, 0x3466U, 0x0356U,
        0x2f67U, 0x1857U, 0x4107U, 0x7637U, 0xf3a7U, 0xc497U, 0x9dc7U, 0xaaf7U,
        0xc5a5U, 0xf295U, 0xabc5U, 0x9cf5U, 0x1965U, 0x2e55U, 0x7705U, 0x4035U,
        0x6c04U, 0x5b34U, 0x0264U, 0x3554U, 0xb0c4U, 0x87f4U, 0xdea4U, 0xe994U,
        0x1dadU, 0x2a9dU, 0x73cdU, 0x44fdU, 0xc16dU, 0xf65dU, 0xaf0dU, 0x983dU,
        0xb40cU, 0x833cU, 0xda6cU, 0xed5cU, 0x68ccU, 0x5ffcU, 0x06acU, 0x319cU,
        0x5eceU, 0x69feU, 0x30aeU, 0x079eU, 0x820eU, 0xb53eU, 0xec6eU, 0xdb5eU,
        0xf76fU, 0xc05fU, 0x990fU, 0xae3fU, 0x2bafU, 0x1c9fU, 0x45cfU, 0x72ffU,
        0x9b6bU, 0xac5bU, 0xf50bU, 0xc23bU, 0x47abU, 0x709bU, 0x29cbU, 0x1efbU,
        0x32caU, 0x05faU, 0x5caaU, 0x6b9aU, 0xee0aU, 0xd93aU, 0x806aU, 0xb75aU,
        0xd808U, 0xef38U, 0xb668U, 0x8158U, 0x04c8U, 0x33f8U, 0x6aa8U, 0x5d98U,
        0x71a9U, 0x4699U, 0x1fc9U, 0x28f9U, 0xad69U, 0x9a59U, 0xc309U, 0xf439U,
        0x3b5aU, 0x0c6aU, 0x553aU, 0x620aU, 0xe79aU, 0xd0aaU, 0x89faU, 0xbecaU,
        0x92fbU, 0xa5cbU, 0xfc9bU, 0xcbabU, 0x4e3bU, 0x790bU, 0x205bU, 0x176bU,
        0x7839U, 0x4f09U, 0x1659U, 0x2169U, 0xa4f9U, 0x93c9U, 0xca99U, 0xfda9U,
        0xd198U, 0xe6a8U, 0xbff8U, 0x88c8U, 0x0d58U, 0x3a68U, 0x6338U, 0x5408U,
        0xbd9cU, 0x8aacU, 0xd3fcU, 0xe4ccU, 0x615cU, 0x566cU, 0x0f3cU, 0x380cU,
        0x143dU, 0x230dU, 0x7a5dU, 0x4d6dU, 0xc8fdU, 0xffcdU, 0xa69dU, 0x91adU,
        0xfeffU, 0xc9cfU, 0x909fU, 0xa7afU, 0x223fU, 0x150fU, 0x4c5fU, 0x7b6fU,
        0x575eU, 0x606eU, 0x393eU, 0x0e0eU, 0x8b9eU, 0xbcaeU, 0xe5feU, 0xd2ceU,
        0x26f7U, 0x11c7U, 0x4897U, 0x7fa7U, 0xfa37U, 0xcd07U, 0x9457U, 0xa367U,
        0x8f56U, 0xb866U, 0xe136U, 0xd606U, 0x5396U, 0x64a6U, 0x3df6U, 0x0ac6U,
        0x6594U, 0x52a4U, 0x0bf4U, 0x3cc4U, 0xb954U, 0x8e64U, 0xd734U, 0xe004U,
        0xcc35U, 0xfb05U, 0xa255U, 0x9565U, 0x10f5U, 0x27c5U, 0x7e95U, 0x49a5U,
        0xa031U, 0x9701U, 0xce51U, 0xf961U, 0x7cf1U, 0x4bc1U, 0x1291U, 0x25a1U,
        0x0990U, 0x3ea0U, 0x67f0U, 0x50c0U, 0xd550U, 0xe260U, 0xbb30U, 0x8c00U,
        0xe352U, 0xd462U, 0x8d32U, 0xba02U, 0x3f92U, 0x08a2U, 0x51f2U, 0x66c2U,
        0x4af3U, 0x7dc3U, 0x2493U, 0x13a3U, 0x9633U, 0xa103U, 0xf853U, 0xcf63U
    },
    {
        0x0000U, 0x3331U, 0x6662U, 0x5553U, 0xccc4U, 0xfff5U, 0xaaa6U, 0x9997U,
        0x89a9U, 0xba98U, 0xefcbU, 0xdcfaU, 0x456dU, 0x765cU, 0x230fU, 0x103eU,
        0x0373U, 0x3042U, 0x6511U, 0x5620U, 0xcfb7U, 0xfc86U, 0xa9d5U, 0x9ae4U,
        0x8adaU, 0xb9ebU, 0xecb8U, 0xdf89U, 0x461eU, 0x752fU, 0x207cU, 0x134dU,
        0x06e6U, 0x35d7U, 0x6084U, 0x53b5U, 0xca22U, 0xf913U, 0xac40U, 0x9f71U,
        0x8f4fU, 0xbc7eU, 0xe92dU, 0xda1cU, 0x438bU, 0x70baU, 0x25e9U, 0x16d8U,
        0x0595U, 0x36a4U, 0x63f7U, 0x50c6U, 0xc951U, 0xfa60U, 0xaf33U, 0x9c02U,
        0x8c3cU, 0xbf0dU, 0xea5eU, 0xd96fU, 0x40f8U, 0x73c9U, 0x269aU, 0x15abU,
        0x0dccU, 0x3efdU, 0x6baeU, 0x589fU, 0xc108U, 0xf239U, 0xa76aU, 0x945bU,
        0x8465U, 0xb754U, 0xe207U, 0xd136U, 0x48a1U, 0x7b90U, 0x2ec3U, 0x1df2U,
        0x0ebfU, 0x3d8eU, 0x68ddU, 0x5becU, 0xc27bU, 0xf14aU, 0xa419U, 0x9728U,
        0x8716U, 0xb427U, 0xe174U, 0xd245U, 0x4bd2U, 0x78e3U, 0x2db0U, 0x1e81U,
        0x0b2aU, 0x381bU, 0x6d48U, 0x5e79U, 0xc7eeU, 0xf4dfU, 0xa18cU, 0x92bdU,
        0x8283U, 0xb1b2U, 0xe4e1U, 0xd7d0U, 0x4e47U, 0x7d76U, 0x2825U, 0x1b14U,
        0x0859U, 0x3b68U, 0x6e3bU, 0x5d0aU, 0xc49dU, 0xf7acU, 0xa2ffU, 0x91ceU,
        0x81f0U, 0xb2c1U, 0xe792U, 0xd4a3U, 0x4d34U, 0x7e05U, 0x2b56U, 0x1867U,
        0x1b98U, 0x28a9U, 0x7dfaU, 0x4ecbU, 0xd75cU, 0xe46dU, 0xb13eU, 0x820fU,
        0x9231U, 0xa100U, 0xf453U, 0xc762U, 0x5ef5U, 0x6dc4U, 0x3897U, 0x0ba6U,
        0x18ebU, 0x2bdaU, 0x7e89U, 0x4db8U, 0xd42fU, 0xe71eU, 0xb24dU, 0x817cU,
        0x9142U, 0xa273U, 0xf720U, 0xc411U, 0x5d86U, 0x6eb7U, 0x3be4U, 0x08d5U,
        0x1d7eU, 0x2e4fU, 0x7b1cU, 0x482dU, 0xd1baU, 0xe28bU, 0xb7d8U, 0x84e9U,
        0x94d7U, 0xa7e6U, 0xf2b5U, 0xc184U, 0x5813U, 0x6b22U, 0x3e71U, 0x0d40U,
        0x1e0dU, 0x2d3cU, 0x786fU, 0x4b5eU, 0xd2c9U, 0xe1f8U, 0xb4abU, 0x879aU,
        0x97a4U, 0xa495U, 0xf1c6U, 0xc2f7U, 0x5b60U, 0x6851U, 0x3d02U, 0x0e33U,
        0x1654U, 0x2565U, 0x7036U, 0x4307U, 0xda90U, 0xe9a1U, 0xbcf2U, 0x8fc3U,
        0x9ffdU, 0xacccU, 0xf99fU, 0xcaaeU, 0x5339U, 0x6008U, 0x355bU, 0x066aU,
        0x1527U, 0x2616U, 0x7345U, 0x4074U, 0xd9e3U, 0xead2U, 0xbf81U, 0x8cb0U,
        0x9c8eU, 0xafbfU, 0xfaecU, 0xc9ddU, 0x504aU, 0x637bU, 0x3628U, 0x0519U,
        0x10b2U, 0x2383U, 0x76d0U, 0x45e1U, 0xdc76U, 0xef47U, 0xba14U, 0x8925U,
        0x991bU, 0xaa2aU, 0xff79U, 0xcc48U, 0x55dfU, 0x66eeU, 0x33bdU, 0x008cU,
        0x13c1U, 0x20f0U, 0x75a3U, 0x4692U, 0xdf05U, 0xec34U, 0xb967U, 0x8a56U,
        0x9a68U, 0xa959U, 0xfc0aU, 0xcf3bU, 0x56acU, 0x659dU, 0x30ceU, 0x03ffU
    }
};

static const uint32 crc32_tab[] =
    {0x00000000L, 0x77073096L, 0xee0e612cL, 0x990951baL, 0x076dc419L, 0x706af48fL, 0xe963a535L,
     0x9e6495a3L, 0x0edb8832L, 0x79dcb8a4L, 0xe0d5e91eL, 0x97d2d988L, 0x09b64c2bL, 0x7eb17cbdL,
     0xe7b82d07L, 0x90bf1d91L, 0x1db71064L, 0x6ab020f2L, 0xf3b97148L, 0x84be41deL, 0x1adad47dL,
     0x6ddde4ebL, 0xf4d4b551L, 0x83d385c7L, 0x136c9856L, 0x646ba8c0L, 0xfd62f97aL, 0x8a65c9ecL,
     0x14015c4fL, 0x63066cd9L, 0xfa0f3d63L, 0x8d080df5L, 0x3b6e20c8L, 0x4c69105eL, 0xd56041e4L,
     0xa2677172L, 0x3c03e4d1L, 0x4b04d447L, 0xd20d85fdL, 0xa50ab56bL, 0x35b5a8faL, 0x42b2986cL,
     0xdbbbc9d6L, 0xacbcf940L, 0x32d86ce3L, 0x45df5c75L, 0xdcd60dcfL, 0xabd13d59L, 0x26d930acL,
     0x51de003aL, 0xc8d75180L, 0xbfd06116L, 0x21b4f4b5L, 0x56b3c423L, 0xcfba9599L, 0xb8bda50fL,
     0x2802b89eL, 0x5f058808L, 0xc60cd9b2L, 0xb10be924L, 0x2f6f7c87L, 0x58684c11L, 0xc1611dabL,
     0xb6662d3dL, 0x76dc4190L, 0x01db7106L, 0x98d220bcL, 0xefd5102aL, 0x71b18589L, 0x06b6b51fL,
     0x9fbfe4a5L, 0xe8b8d433L, 0x7807c9a2L, 0x0f00f934L, 0x9609a88eL, 0xe10e9818L, 0x7f6a0dbbL,
     0x086d3d2dL, 0x91646c97L, 0xe6635c01L, 0x6b6b51f4L, 0x1c6c6162L, 0x856530d8L, 0xf262004eL,
     0x6c0695edL, 0x1b01a57bL, 0x8208f4c1L, 0xf50fc457L, 0x65b0d9c6L, 0x12b7e950L, 0x8bbeb8eaL,
     0xfcb9887cL, 0x62dd1ddfL, 0x15da2d49L, 0x8cd37cf3L, 0xfbd44c65L, 0x4db26158L, 0x3ab551ceL,
     0xa3bc0074L, 0xd4bb30e2L, 0x4adfa541L, 0x3dd895d7L, 0xa4d1c46dL, 0xd3d6f4fbL, 0x4369e96aL,
     0x346ed9fcL, 0xad678846L, 0xda60b8d0L, 0x44042d73L, 0x33031de5L, 0xaa0a4c5fL, 0xdd0d7cc9L,
     0x5005713cL, 0x270241aaL, 0xbe0b1010L, 0xc90c2086L, 0x5768b525L, 0x206f85b3L, 0xb966d409L,
     0xce61e49fL, 0x5edef90eL, 0x29d9c998L, 0xb0d09822L, 0xc7d7a8b4L, 0x59b33d17L, 0x2eb40d81L,
     0xb7bd5c3bL, 0xc0ba6cadL, 0xedb88320L, 0x9abfb3b6L, 0x03b6e20cL, 0x74b1d29aL, 0xead54739L,
     0x9dd277afL, 0x04db2615L, 0x73dc1683L, 0xe3630b12L, 0x94643b84L, 0x0d6d6a3eL, 0x7a6a5aa8L,
     0xe40ecf0bL, 0x9309ff9dL, 0x0a00ae27L, 0x7d079eb1L, 0xf00f9344L, 0x8708a3d2L, 0x1e01f268L,
     0x6906c2feL, 0xf762575dL, 0x806567cbL, 0x196c3671L, 0x6e6b06e7L, 0xfed41b76L, 0x89d32be0L,
     0x10da7a5aL, 0x67dd4accL, 0xf9b9df6fL, 0x8ebeeff9L, 0x17b7be43L, 0x60b08ed5L, 0xd6d6a3e8L,
     0xa1d1937eL, 0x38d8c2c4L, 0x4fdff252L, 0xd1bb67f1L, 0xa6bc5767L, 0x3fb506ddL, 0x48b2364bL,
     0xd80d2bdaL, 0xaf0a1b4cL, 0x36034af6L, 0x41047a60L, 0xdf60efc3L, 0xa867df55L, 0x316e8eefL,
     0x4669be79L, 0xcb61b38cL, 0xbc66831aL, 0x256fd2a0L, 0x5268e236L, 0xcc0c7795L, 0xbb0b4703L,
     0x220216b9L, 0x5505262fL, 0xc5ba3bbeL, 0xb2bd0b28L, 0x2bb45a92L, 0x5cb36a04L, 0xc2d7ffa7L,
     0xb5d0cf31L, 0x2cd99e8bL, 0x5bdeae1dL, 0x9b64c2b0L, 0xec63f226L, 0x756aa39cL, 0x026d930aL,
     0x9c0906a9L, 0xeb0e363fL, 0x72076785L, 0x05005713L, 0x95bf4a82L, 0xe2b87a14L, 0x7bb12baeL,
     0x0cb61b38L, 0x92d28e9bL, 0xe5d5be0dL, 0x7cdcefb7L, 0x0bdbdf21L, 0x86d3d2d4L, 0xf1d4e242L,
     0x68ddb3f8L, 0x1fda836eL, 0x81be16cdL, 0xf6b9265bL, 0x6fb077e1L, 0x18b74777L, 0x88085ae6L,
     0xff0f6a70L, 0x66063bcaL, 0x11010b5cL, 0x8f659effL, 0xf862ae69L, 0x616bffd3L, 0x166ccf45L,
     0xa00ae278L, 0xd70dd2eeL, 0x4e048354L, 0x3903b3c2L, 0xa7672661L, 0xd06016f7L, 0x4969474dL,
     0x3e6e77dbL, 0xaed16a4aL, 0xd9d65adcL, 0x40df0b66L, 0x37d83bf0L, 0xa9bcae53L, 0xdebb9ec5L,
     0x47b2cf7fL, 0x30b5ffe9L, 0xbdbdf21cL, 0xcabac28aL, 0x53b39330L, 0x24b4a3a6L, 0xbad03605L,
     0xcdd70693L, 0x54de5729L, 0x23d967bfL, 0xb3667a2eL, 0xc4614ab8L, 0x5d681b02L, 0x2a6f2b94L,
     0xb40bbe37L, 0xc30c8ea1L, 0x5a05df1bL, 0x2d02ef8dL};

/*
    This routine converts compressed Unicode to standard
 */
NTSTATUS
UDFDecompressUnicode(IN OUT PUNICODE_STRING UName,
                     IN uint8 *CS0,
                     IN SIZE_T Length,
                     OUT uint16 *valueCRC)
{
    SIZE_T Chars, i;
    PWCHAR Buffer;
    uint8 CompID;

    if (valueCRC)
        *valueCRC = 0;
    if (!UName)
        return STATUS_INVALID_PARAMETER;
    UName->Buffer = NULL;
    UName->Length = UName->MaximumLength = 0;
    if (!Length)
        return STATUS_SUCCESS;
    if (!CS0)
        return STATUS_FILE_CORRUPT_ERROR;
    CompID = CS0[0];
    Chars = Length - 1;
    if (CompID == UDF_COMP_ID_16)
    {
        if (Chars & 1)
            return STATUS_FILE_CORRUPT_ERROR;
        Chars /= 2;
    }
    else if (CompID != UDF_COMP_ID_8)
        return STATUS_FILE_CORRUPT_ERROR;
    // UNICODE_STRING lengths include a terminator in MaximumLength.
    if (Chars > (0xffffu / sizeof(WCHAR)) - 1)
        return STATUS_FILE_CORRUPT_ERROR;
    Buffer = (PWCHAR)MyAllocatePoolTag__(UDF_FILENAME_MT,
                                         (Chars + 1) * sizeof(WCHAR),
                                         MEM_FNAME_TAG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    for (i = 0; i < Chars; ++i)
    {
        if (CompID == UDF_COMP_ID_16)
            Buffer[i] = (WCHAR)((CS0[1 + 2 * i] << 8) | CS0[2 + 2 * i]);
        else
            Buffer[i] = (WCHAR)CS0[1 + i];
    }
    Buffer[Chars] = 0;
    UName->Buffer = Buffer;
    UName->Length = (uint16)(Chars * sizeof(WCHAR));
    UName->MaximumLength = UName->Length + sizeof(WCHAR);
    if (valueCRC)
        *valueCRC = UDFCrc(CS0 + 1, Length - 1, 0);
    return STATUS_SUCCESS;
} // end UDFDecompressUnicode()

/*
    This routine converts standard Unicode to compressed
 */
void __fastcall UDFCompressUnicode(IN PUNICODE_STRING UName,
                                   IN OUT uint8 **_CS0,
                                   IN OUT PSIZE_T Length)
{
    uint8 *CS0;
    uint8 compID;
    uint16 unicodeIndex;
    uint32 i, len;
    PWCHAR Buff;

    if (!_CS0 || !Length)
        return;
    *_CS0 = NULL;
    *Length = 0;
    if (!UName || (UName->Length % sizeof(WCHAR)) ||
        UName->Length > UName->MaximumLength || (UName->Length && !UName->Buffer))
        return;
    len = (UName->Length) / sizeof(WCHAR);
    compID = (!len) ? 0 : UDF_COMP_ID_8;
    // check for uncompressable characters
    Buff = UName->Buffer;
    for (i = 0; i < len; i++, Buff++)
    {
        if ((*Buff) & 0xff00)
        {
            compID = UDF_COMP_ID_16;
            break;
        }
    }

    uint32 Bytes = ((compID == UDF_COMP_ID_8) ? 1 : 2) * len + 1;
    CS0 = (uint8 *)MyAllocatePool__(NonPagedPool, Bytes);
    if (!CS0)
        return;
    *Length = Bytes;

    CS0[0] = compID;
    *_CS0 = CS0;
    // init loop
    CS0++;
    unicodeIndex = 0;
    Buff = UName->Buffer;
    if (compID == UDF_COMP_ID_16)
    {
        // Loop through all the bytes.
        while (unicodeIndex < len)
        {
            // Move the 2nd byte to the low bits of the compressed unicode char.
            *CS0 = (uint8)((*Buff) >> 8);
            CS0++;
            *CS0 = (uint8)(*Buff);
            CS0++;
            Buff++;
            unicodeIndex++;
        }
    }
    else
    {
        // Loop through all the bytes.
        while (unicodeIndex < len)
        {
            *CS0 = (uint8)(*Buff);
            CS0++;
            Buff++;
            unicodeIndex++;
        }
    }
} // end UDFCompressUnicode()

/*
NTSTATUS UDFFindFile__(IN PVCB Vcb,
                                IN BOOLEAN IgnoreCase,
                                IN PUNICODE_STRING Name,
                                IN PUDF_FILE_INFO DirInfo)
          see 'Udf_info.h'
*/

/*
    This routine reads (Extended)FileEntry according to FileDesc
 */
NTSTATUS
UDFReadFileEntry(IN PIRP_CONTEXT IrpContext,
                 IN PVCB Vcb,
                 IN long_ad *Icb,
                 IN OUT PFILE_ENTRY FileEntry, // here we can also get ExtendedFileEntry
                 IN OUT uint16 *Ident)
{
    NTSTATUS status;

    if (!NT_SUCCESS(status = UDFReadTagged(IrpContext,
                                           Vcb,
                                           (int8 *)FileEntry,
                                           UDFPartLbaToPhys(Vcb, &(Icb->extLocation)),
                                           Icb->extLocation.logicalBlockNum,
                                           Ident)))
        return status;
    if ((FileEntry->descTag.tagIdent != TID_FILE_ENTRY) &&
        (FileEntry->descTag.tagIdent != TID_EXTENDED_FILE_ENTRY))
    {
        UDFPrint(("  Not a FileEntry (lbn=%x, tag=%x)\n",
                  Icb->extLocation.logicalBlockNum,
                  FileEntry->descTag.tagIdent));
        return STATUS_FILE_CORRUPT_ERROR;
    }
    return STATUS_SUCCESS;
} // UDFReadFileEntry()

/*
    This routine initializes Tag structure. It must be called after all
    manual settings to generate valid CRC & Checksum
 */
void
UDFSetUpTag(IN PVCB Vcb,
            IN tag *Tag,
            IN uint16 DataLen, // total length of descriptor _including_ icbTag
            IN uint32 TagLoc,
            IN uint16 skip)
{
    uint32 i;
    int8 *tb;

    AdPrint(("UDF: SetTag Loc=%x(%x), tagIdent=%x, skip=%x\n",
             TagLoc,
             Tag->tagLocation,
             Tag->tagIdent,
             skip));

    AdPrint(("Vcb->NSRDesc=%x, DataLen=%x, sizeof(tag)=%x descCRCLength=%x\n",
             Vcb->NSRDesc,
             DataLen,
             sizeof(tag),
             Tag->descCRCLength));
    if (DataLen)
        DataLen -= sizeof(tag); // Don't do this here (not all DataLen include the tag)
    //    int8* Data = ((int8*)Tag) + sizeof(tag);
    // Ecma-167 states, that all implementations
    // shall set this field to '3' even if
    // disc contains descriptors recorded with
    // value '2'
    // But we should ignore this to make happy othe UDF implementations :(
    Tag->descVersion = (Vcb->NSRDesc & VRS_NSR03_FOUND) ? 3 : 2;
    Tag->tagLocation = TagLoc;
    Tag->tagSerialNum = (uint16)(Vcb->SerialNumber);
    Tag->descCRCLength = DataLen;
    Tag->descCRC = UDFCrc((uint8 *)(Tag + 1 + skip), DataLen - skip, (skip ? Tag->descCRC : 0));
    Tag->tagChecksum = 0;
    tb = ((int8 *)Tag);
    for (i = 0; i < sizeof(tag); i++, tb++)
        Tag->tagChecksum += (i != 4) ? (*tb) : 0;
    AdPrint(("UDF tag: descVersion=%x tagSerialNum=%x descCRCLength=%x descCRC=%x tagChecksum=%x\n",
             Tag->descVersion,
             Tag->tagSerialNum,
             Tag->descCRCLength,
             Tag->descCRC,
             Tag->tagChecksum));
} // end UDFSetUpTag()

/*
    This routine builds FileEntry & associated AllocDescs for specified
    extent.
 */
NTSTATUS
UDFBuildFileEntry(IN PIRP_CONTEXT IrpContext,
                  IN PVCB Vcb,
                  IN PUDF_FILE_INFO DirInfo,
                  IN PUDF_FILE_INFO FileInfo,
                  IN uint32 PartNum,
                  IN uint16 AllocMode, // short/long/ext/in-icb
                  IN uint32 ExtAttrSz,
                  IN BOOLEAN Extended)
{
    PFILE_ENTRY FileEntry = NULL;
    NTSTATUS status = STATUS_SUCCESS;
    EntityID *eID;
    uint32 l;
    EXTENT_INFO _FEExtInfo = {0};
    uint16 *lcp;
    BOOLEAN Reserved = FALSE, StoreStarted = FALSE, Uncertain = FALSE;
    BOOLEAN Transferred = FALSE;

    ASSERT(!ExtAttrSz);
    l = Extended ? sizeof(EXTENDED_FILE_ENTRY) : sizeof(FILE_ENTRY);
    if (!FileInfo || FileInfo->Dloc || PartNum >= Vcb->PartitionMaps ||
        l > Vcb->SectorSize || ExtAttrSz > Vcb->SectorSize - l)
        return STATUS_INVALID_PARAMETER;
    l += ExtAttrSz;

    /* Allocate the private sector buffer before reserving media or adding
     * a Dloc to the cache. No allocation follows successful cache insertion. */
    _SEH2_TRY
    {
        FileEntry = (PFILE_ENTRY)MyAllocatePoolTag__(NonPagedPool, Vcb->SectorSize, MEM_FE_TAG);
        if (!FileEntry)
            try_return(status = STATUS_INSUFFICIENT_RESOURCES);
        RtlZeroMemory(FileEntry, Vcb->SectorSize);
        status = UDFAllocateFESpace(IrpContext, Vcb, DirInfo, PartNum, &_FEExtInfo, l);
        if (status == STATUS_PENDING)
            status = STATUS_IO_DEVICE_ERROR;
        if (!NT_SUCCESS(status))
        {
            if (_FEExtInfo.Mapping)
                Uncertain = TRUE;
            try_return(status);
        }
        if (!_FEExtInfo.Mapping || !_FEExtInfo.Mapping[0].extLocation ||
            _FEExtInfo.Mapping[0].extLocation >= LBA_NOT_ALLOCATED ||
            (_FEExtInfo.Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK) != Vcb->SectorSize ||
            _FEExtInfo.Mapping[1].extLength)
        {
            Uncertain = TRUE;
            try_return(status = STATUS_FILE_CORRUPT_ERROR);
        }
        Reserved = TRUE;

        // set up in-memory FE structure
        FileEntry->icbTag.flags = AllocMode;
        FileEntry->icbTag.fileType = UDF_FILE_TYPE_REGULAR;
        FileEntry->icbTag.numEntries = 1;
        FileEntry->icbTag.strategyType = 4;
        FileEntry->descTag.tagIdent = Extended ? TID_EXTENDED_FILE_ENTRY : TID_FILE_ENTRY;
        FileEntry->descTag.tagLocation =
            UDFPhysLbaToPart(Vcb, PartNum, _FEExtInfo.Mapping[0].extLocation);
        FileEntry->uid = -1;
        FileEntry->gid = -1;

        if (Extended)
        {
            eID = &(((PEXTENDED_FILE_ENTRY)FileEntry)->impIdent);
            lcp = &(((PEXTENDED_FILE_ENTRY)FileEntry)->fileLinkCount);
            ((PEXTENDED_FILE_ENTRY)FileEntry)->checkpoint = 1;
        }
        else
        {
            eID = &(FileEntry->impIdent);
            lcp = &(FileEntry->fileLinkCount);
            ((PFILE_ENTRY)FileEntry)->checkpoint = 1;
        }

        UDFSetEntityID_imp(eID, UDF_ID_DEVELOPER);

        *lcp = 0;

        /* A collision means the allocator/cache disagree. Do not return
         * that sector to the free bitmap: a live FE may still own it. */
        StoreStarted = TRUE;
        status = UDFStoreNewDloc(Vcb, FileInfo, _FEExtInfo.Mapping[0].extLocation);
        if (!NT_SUCCESS(status))
        {
            if (status == STATUS_FILE_CORRUPT_ERROR)
                Uncertain = TRUE;
            try_return(status);
        }
        FileInfo->Dloc->FELoc = _FEExtInfo;
        FileInfo->Dloc->FileEntry = (tag *)FileEntry;
        FileInfo->Dloc->FileEntryLen = l;
        FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
        Transferred = TRUE;
    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        if (!Transferred)
        {
            if (_SEH2_AbnormalTermination() &&
                (StoreStarted || (!Reserved && _FEExtInfo.Mapping)))
                Uncertain = TRUE;
            if (Uncertain)
                UDFCowFail(Vcb, _SEH2_AbnormalTermination() ? STATUS_IO_DEVICE_ERROR : status);
            if (FileInfo->Dloc)
            {
                /* Retain the indexed owner after an interrupted insertion. */
                FileInfo->Dloc->FELoc = _FEExtInfo;
                FileInfo->Dloc->FileEntry = (tag *)FileEntry;
                FileInfo->Dloc->FileEntryLen = l;
                UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
            }
            else
            {
                _SEH2_TRY
                {
                    if (Reserved && !Uncertain)
                        UDFFreeFESpace(Vcb, DirInfo, &_FEExtInfo);
                }
                _SEH2_FINALLY
                {
                    if (_SEH2_AbnormalTermination())
                        UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
                    if (_FEExtInfo.Mapping)
                        MyFreePool__(_FEExtInfo.Mapping);
                    if (FileEntry)
                        MyFreePool__(FileEntry);
                }
                _SEH2_END;
            }
        }
    }
    _SEH2_END;
    return status;
} // end UDFBuildFileEntry()

/*
    This routine builds ExtentInfo for specified (Ex)FileEntry & associated
    AllocDescs
 */
NTSTATUS
UDFLoadExtInfo(IN PIRP_CONTEXT IrpContext,
               IN PVCB Vcb,
               IN PFILE_ENTRY fe,
               IN PLONG_AD fe_loc,
               IN OUT PEXTENT_INFO FExtInfo, // user data
               IN OUT PEXTENT_INFO AExtInfo  // alloc descs
)
{
    EXTENT_AD TmpExt;
    PEXTENT_MAP Mapping;
    uint32 Offset;
    uint64 Length;

    Mapping = UDFReadMappingFromXEntry(IrpContext,
                                        Vcb,
                                        fe_loc->extLocation.partitionReferenceNum,
                                        (tag *)fe,
                                        &Offset,
                                        AExtInfo);
    if (!Mapping && !Offset)
        return STATUS_UNSUCCESSFUL;
    Length = (fe->descTag.tagIdent == TID_FILE_ENTRY)
                 ? fe->informationLength : ((PEXTENDED_FILE_ENTRY)fe)->informationLength;
    if (!Mapping)
    {
        /* Preserve the original FE/AED owner until the replacement embedded
         * data map is complete, including its physical range validation. */
        TmpExt.extLength = fe_loc->extLength & UDF_EXTENT_LENGTH_MASK;
        if ((fe_loc->extLength >> 30) != EXTENT_RECORDED_ALLOCATED ||
            Offset > TmpExt.extLength || Length > TmpExt.extLength - Offset)
            return STATUS_FILE_CORRUPT_ERROR;
        TmpExt.extLocation = UDFPartLbaToPhys(Vcb, &(fe_loc->extLocation));
        if (TmpExt.extLocation == LBA_OUT_OF_EXTENT)
            return STATUS_FILE_CORRUPT_ERROR;
        Mapping = UDFExtentToMapping(&TmpExt);
        if (!Mapping)
            return STATUS_INSUFFICIENT_RESOURCES;
        if (AExtInfo->Mapping)
            MyFreePool__(AExtInfo->Mapping);
        AExtInfo->Mapping = NULL;
        AExtInfo->Offset = 0;
        AExtInfo->Length = 0;
    }
    FExtInfo->Mapping = Mapping;
    FExtInfo->Offset = Offset;
    FExtInfo->Length = Length;
    FExtInfo->Modified = FALSE;

    return STATUS_SUCCESS;
} // end UDFLoadExtInfo()

/*
    This routine builds FileIdent for specified FileEntry.
    We shall call UDFSetUpTag after all other initializations
    This structure is a precise copy of on-disk FileIdent
    structure. All modifications of it (including memory block
    size) are reflected on Directory extent. This, allocation of
    too long block (without changes in ImpUseLen) will lead to
    unreadable Directory
 */
NTSTATUS
UDFBuildFileIdent(IN PVCB Vcb,
                  IN PUNICODE_STRING fn,
                  IN PLONG_AD FileEntryIcb, // virtual address of FileEntry
                  IN uint32 ImpUseLen,
                  OUT PFILE_IDENT_DESC *_FileId,
                  OUT uint32 *FileIdLen)
{
    PFILE_IDENT_DESC FileId;
    uint8 *CS0;
    SIZE_T Nlen;
    uint32 l;
    if (!_FileId || !FileIdLen)
        return STATUS_INVALID_PARAMETER;
    *_FileId = NULL;
    *FileIdLen = 0;
    if (!fn || !FileEntryIcb || ImpUseLen > 0xffffu ||
        (ImpUseLen & 3) || (fn->Length % sizeof(WCHAR)))
        return STATUS_INVALID_PARAMETER;
    // prepare filename
    UDFCompressUnicode(fn, &CS0, &Nlen);
    if (!CS0)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (Nlen < 2)
    {
        Nlen = 0;
    }
    else if (Nlen > UDF_NAME_LEN)
    {
        if (CS0)
            MyFreePool__(CS0);
        return STATUS_OBJECT_NAME_INVALID;
    }
    // allocate memory for FI
    l = (sizeof(FILE_IDENT_DESC) + Nlen + ImpUseLen + 3) & ~((uint32)3);
    if (l > 0xffffu)
    {
        MyFreePool__(CS0);
        return STATUS_INVALID_PARAMETER;
    }
    FileId = (PFILE_IDENT_DESC)MyAllocatePoolTag__(NonPagedPool, l, MEM_FID_TAG);
    if (!FileId)
    {
        if (CS0)
            MyFreePool__(CS0);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    // fill FI structure
    RtlZeroMemory((int8 *)FileId, l);
    RtlCopyMemory(((int8 *)(FileId + 1)) + ImpUseLen, CS0, Nlen);
    FileId->descTag.tagIdent = TID_FILE_IDENT_DESC;
    FileId->fileVersionNum = 1;
    FileId->lengthOfImpUse = (uint16)ImpUseLen;
    FileId->lengthFileIdent = (uint8)Nlen;
    FileId->icb = *FileEntryIcb;
    *_FileId = FileId;
    *FileIdLen = l;

    if (CS0)
        MyFreePool__(CS0);
    return STATUS_SUCCESS;
} // end UDFBuildFileIdent()

static void
UDFAddToStreamOwnerSize(IN PUDF_FILE_INFO StreamInfo, IN int64 Delta)
{
    if (!Delta || !UDFIsAStream(StreamInfo) || !StreamInfo->ParentFile->ParentFile)
        return;

    PUDF_DATALOC_INFO OwnerDloc = StreamInfo->ParentFile->ParentFile->Dloc;
    if (OwnerDloc && OwnerDloc->FileEntry &&
        (OwnerDloc->FileEntry->tagIdent == TID_EXTENDED_FILE_ENTRY))
    {
        ((PEXTENDED_FILE_ENTRY)(OwnerDloc->FileEntry))->objectSize += Delta;
        OwnerDloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
    }
}

/*
    This routine sets informationLength field in (Ext)FileEntry
 */
void
UDFSetFileSize(IN PUDF_FILE_INFO FileInfo, IN int64 Size)
{
    int64 StreamsSize;
    uint16 Ident;
    //    PDIR_INDEX_ITEM DirIndex;

    ValidateFileInfo(FileInfo);
    AdPrint(("UDFSetFileSize: %I64x, FI %x\n", Size, FileInfo));

    //AdPrint(("  Dloc %x\n", FileInfo->Dloc));
    FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
    //AdPrint(("  FileEntry %x\n", FileInfo->Dloc->FileEntry));
    Ident = FileInfo->Dloc->FileEntry->tagIdent;
    //AdPrint(("  Ident %x\n", Ident));
    if (Ident == TID_FILE_ENTRY)
    {
        PFILE_ENTRY fe = (PFILE_ENTRY)(FileInfo->Dloc->FileEntry);
        //AdPrint(("  fe %x\n", fe));
        fe->informationLength = Size;
    }
    else if (Ident == TID_EXTENDED_FILE_ENTRY)
    {
        PEXTENDED_FILE_ENTRY fe = (PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry);
        //AdPrint(("  ext-fe %x\n", fe));
        UDFPrint(("informationLength %x objectSize %x\n", Size, fe->objectSize));
        StreamsSize =
            (fe->objectSize > fe->informationLength) ? (fe->objectSize - fe->informationLength) : 0;
        UDFAddToStreamOwnerSize(FileInfo, Size - fe->informationLength);
        fe->informationLength = Size;
        fe->objectSize = fe->informationLength + StreamsSize;
    }
    /*    if (DirIndex = UDFDirIndex(UDFGetDirIndexByFileInfo(FileInfo),FileInfo->Index) ) {
        DirIndex->FileSize = Size;
    }*/
    //AdPrint(("UDFSetFileSize: ok\n"));
    return;
} // end UDFSetFileSize()

void
UDFSetFileSizeInDirNdx(IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo, IN int64 *ASize)
{
    uint16 Ident;
    PDIR_INDEX_ITEM DirIndex;

    ValidateFileInfo(FileInfo);
    if (ASize)
    {
        AdPrint(("UDFSetFileSizeInDirNdx: %I64x\n", *ASize));
    }
    else
    {
        AdPrint(("UDFSetFileSizeInDirNdx: sync\n"));
    }

    DirIndex = UDFDirIndex(UDFGetDirIndexByFileInfo(FileInfo), FileInfo->Index);
    if (!DirIndex)
        return;

    Ident = FileInfo->Dloc->FileEntry->tagIdent;
    if (Ident == TID_FILE_ENTRY)
    {
        PFILE_ENTRY fe = (PFILE_ENTRY)(FileInfo->Dloc->FileEntry);
        DirIndex->FileSize = fe->informationLength;
        if (ASize)
        {
            DirIndex->AllocationSize = *ASize;
            //        } else {
            // DirIndex->AllocationSize =
            //     (fe->informationLength + Vcb->LBlockSize - 1) &
            //     ~(Vcb->LBlockSize - 1);
        }
    }
    else if (Ident == TID_EXTENDED_FILE_ENTRY)
    {
        PEXTENDED_FILE_ENTRY fe = (PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry);
        DirIndex->FileSize = fe->informationLength;
        if (ASize)
        {
            DirIndex->AllocationSize = *ASize;
            //        } else {
            // DirIndex->AllocationSize =
            //     (fe->informationLength + Vcb->LBlockSize - 1) &
            //     ~(Vcb->LBlockSize - 1);
        }
    }
    return;
} // end UDFSetFileSizeInDirNdx()

/*
    This routine gets informationLength field in (Ext)FileEntry
 */
int64
UDFGetFileSize(IN PUDF_FILE_INFO FileInfo)
{
    uint16 Ident;

    ValidateFileInfo(FileInfo);

    Ident = FileInfo->Dloc->FileEntry->tagIdent;
    if (Ident == TID_FILE_ENTRY)
    {
        PFILE_ENTRY fe = (PFILE_ENTRY)(FileInfo->Dloc->FileEntry);
        return fe->informationLength;
    }
    else if (Ident == TID_EXTENDED_FILE_ENTRY)
    {
        PEXTENDED_FILE_ENTRY fe = (PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry);
        return fe->informationLength;
    }
    return (-1);
} // end UDFGetFileSize()

int64
UDFGetFileSizeFromDirNdx(IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo)
{
    PDIR_INDEX_ITEM DirIndex;

    ValidateFileInfo(FileInfo);

    DirIndex = UDFDirIndex(UDFGetDirIndexByFileInfo(FileInfo), FileInfo->Index);
    if (!DirIndex)
        return -1;

    return DirIndex->FileSize;
} // end UDFGetFileSizeFromDirNdx()

/*
    This routine sets lengthAllocDesc field in (Ext)FileEntry
 */
/* Length of the allocation descriptors stored in the FE block itself. When
 * the sequence continues in an Allocation Extent Descriptor, the FE block
 * ends with padding that is too short for another descriptor. Keep it out
 * of L_AD, which must be a whole number of descriptors. */
static uint32
UDFInFEAllocDescLen(IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo, IN uint16 IcbFlags)
{
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;
    uint32 Space, AdSize;

    if (!Dloc->AllocLoc.Length)
        return (uint32)(Dloc->DataLoc.Length);
    Space = min(Vcb->SectorSize, Dloc->AllocLoc.Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK);
    if (Dloc->AllocLoc.Offset >= Space)
        return (uint32)(Dloc->AllocLoc.Length);
    Space -= Dloc->AllocLoc.Offset;
    if ((uint64)Dloc->AllocLoc.Length <= Space)
        return (uint32)(Dloc->AllocLoc.Length);
    switch (IcbFlags & ICB_FLAG_ALLOC_MASK)
    {
        case ICB_FLAG_AD_SHORT:
            AdSize = sizeof(SHORT_AD);
            break;
        case ICB_FLAG_AD_LONG:
            AdSize = sizeof(LONG_AD);
            break;
        case ICB_FLAG_AD_EXTENDED:
            AdSize = sizeof(EXT_AD);
            break;
        default:
            return Space;
    }
    return Space - (Space % AdSize);
}

void
UDFSetAllocDescLen(IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo)
{
    uint16 Ident;

    ValidateFileInfo(FileInfo);
    FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
    Ident = FileInfo->Dloc->FileEntry->tagIdent;
    if (Ident == TID_FILE_ENTRY)
    {
        PFILE_ENTRY fe = (PFILE_ENTRY)(FileInfo->Dloc->FileEntry);
        fe->lengthAllocDescs = UDFInFEAllocDescLen(Vcb, FileInfo, fe->icbTag.flags);
    }
    else if (Ident == TID_EXTENDED_FILE_ENTRY)
    {
        PEXTENDED_FILE_ENTRY fe = (PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry);
        fe->lengthAllocDescs = UDFInFEAllocDescLen(Vcb, FileInfo, fe->icbTag.flags);
    }
} // end UDFSetAllocDescLen()

/*
    This routine changes fileLinkCount field in (Ext)FileEntry
 */
void
UDFChangeFileLinkCount(IN PUDF_FILE_INFO FileInfo, IN BOOLEAN Increase)
{
    uint16 Ident;

    ValidateFileInfo(FileInfo);

    FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
    Ident = FileInfo->Dloc->FileEntry->tagIdent;
    if (Ident == TID_FILE_ENTRY)
    {
        PFILE_ENTRY fe = (PFILE_ENTRY)(FileInfo->Dloc->FileEntry);
        if (Increase)
        {
            fe->fileLinkCount++;
        }
        else
        {
            fe->fileLinkCount--;
        }
        if (fe->fileLinkCount & 0x8000)
            fe->fileLinkCount = 0xffff;
        return;
    }
    else if (Ident == TID_EXTENDED_FILE_ENTRY)
    {
        PEXTENDED_FILE_ENTRY fe = (PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry);
        if (Increase)
        {
            fe->fileLinkCount++;
        }
        else
        {
            fe->fileLinkCount--;
        }
        if (fe->fileLinkCount & 0x8000)
            fe->fileLinkCount = 0xffff;
        return;
    }
    return;
} // end UDFChangeFileLinkCount()

/*
    This routine gets fileLinkCount field from (Ext)FileEntry
 */
uint16
UDFGetFileLinkCount(IN PUDF_FILE_INFO FileInfo)
{
    uint16 Ident;

    ValidateFileInfo(FileInfo);

    if (!FileInfo->Dloc->FileEntry)
        return 1;
    Ident = FileInfo->Dloc->FileEntry->tagIdent;
    if (Ident == TID_FILE_ENTRY)
    {
        return ((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->fileLinkCount;
    }
    else if (Ident == TID_EXTENDED_FILE_ENTRY)
    {
        return ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))->fileLinkCount;
    }
    return UDF_INVALID_LINK_COUNT;
} // end UDFGetFileLinkCount()

uint16
UDFGetFileNameLinkCount(IN PUDF_FILE_INFO FileInfo)
{
    uint16 LinkCount;

    LinkCount = UDFGetFileLinkCount(FileInfo);

    if (LinkCount && (LinkCount != UDF_INVALID_LINK_COUNT) && !UDFIsAStreamDir(FileInfo) &&
        UDFHasAStreamDir(FileInfo) && !UDFIsSDirDeleted(FileInfo->Dloc->SDirInfo))
    {
        LinkCount--;
    }

    return LinkCount;
}

#ifdef UDF_CHECK_UTIL
/*
    This routine sets fileLinkCount field in (Ext)FileEntry
 */
void
UDFSetFileLinkCount(IN PUDF_FILE_INFO FileInfo, uint16 LinkCount)
{
    uint16 Ident;

    ValidateFileInfo(FileInfo);

    if (!FileInfo->Dloc->FileEntry)
        return;
    Ident = FileInfo->Dloc->FileEntry->tagIdent;
    if (Ident == TID_FILE_ENTRY)
    {
        ((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->fileLinkCount = LinkCount;
    }
    else if (Ident == TID_EXTENDED_FILE_ENTRY)
    {
        ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))->fileLinkCount = LinkCount;
    }
    return;
} // end UDFSetFileLinkCount()
#endif //UDF_CHECK_UTIL

/*
    This routine gets lengthExtendedAttr field in (Ext)FileEntry
 */
uint32
UDFGetFileEALength(IN PUDF_FILE_INFO FileInfo)
{
    uint16 Ident;

    ValidateFileInfo(FileInfo);

    if (!FileInfo->Dloc->FileEntry)
        return 1;
    Ident = FileInfo->Dloc->FileEntry->tagIdent;

    if (Ident == TID_FILE_ENTRY)
    {
        return ((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->lengthExtendedAttr;
    }
    else if (Ident == TID_EXTENDED_FILE_ENTRY)
    {
        return ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))->lengthExtendedAttr;
    }
    return 0;
} // end UDFGetFileEALength()

/*
    This routine sets UniqueID field in (Ext)FileEntry
 */
NTSTATUS
UDFAllocateFileUID(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, OUT PULONGLONG UniqueId)
{
    ULONGLONG next, after, oldEnd, newEnd;
    NTSTATUS status;

    *UniqueId = 0;
    /* Make the volume's OPEN checkpoint durable before an ID can reach an
     * FE or FID.  The bitmap resource also serializes the 64-bit counter on
     * i386 and all LVID writers, including the clean-close path. */
    status = UDFOpenIntegrityForWrite(IrpContext, Vcb, FALSE);
    if (!NT_SUCCESS(status))
        return status;

    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    next = Vcb->NextUniqueId;
    if ((uint32)next < 16)
        next += 16 - (uint32)next;
    if (next == ~(ULONGLONG)0)
    {
        status = STATUS_INTEGER_OVERFLOW;
        goto release;
    }
    after = next + 1;
    if ((uint32)after == 0)
        after += 16;

    if (Vcb->LvidJournalState == 1 && after > Vcb->UniqueIdReservedEnd)
    {
        oldEnd = Vcb->UniqueIdReservedEnd;
        newEnd = after > ~(ULONGLONG)0 - 4096 ? ~(ULONGLONG)0 : after + 4096;
        Vcb->UniqueIdReservedEnd = newEnd;
        status = UDFUpdateLogicalVolInt(IrpContext, Vcb, FALSE);
        if (NT_SUCCESS(status))
            status = UDFBarrierFlushDevice(Vcb->TargetDeviceObject);
        if (!NT_SUCCESS(status))
        {
            Vcb->UniqueIdReservedEnd = oldEnd;
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
            goto release;
        }
    }
    Vcb->NextUniqueId = after;
    *UniqueId = next;
    status = STATUS_SUCCESS;

release:
    UDFReleaseResource(&(Vcb->BitMapResource1));
    return status;
}

void
UDFSetFileUID(IN PUDF_FILE_INFO FileInfo, IN ULONGLONG UniqueId)
{
    uint16 Ident;

    ValidateFileInfo(FileInfo);

    /*
     * UID = FileInfo->Dloc->FELoc.Mapping[0].extLocation |
     *       (FileInfo->ParentFile ?
     *        (((int64)(FileInfo->ParentFile->Dloc->FELoc.Mapping[0].extLocation)) << 32) : 0);
     */

    FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
    Ident = FileInfo->Dloc->FileEntry->tagIdent;
    if (Ident == TID_FILE_ENTRY)
    {
        PFILE_ENTRY fe = (PFILE_ENTRY)(FileInfo->Dloc->FileEntry);
        fe->uniqueID = UniqueId;
    }
    else if (Ident == TID_EXTENDED_FILE_ENTRY)
    {
        PEXTENDED_FILE_ENTRY fe = (PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry);
        fe->uniqueID = UniqueId;
    }
    if (FileInfo->FileIdent)
        ((struct FidADImpUse *)&(FileInfo->FileIdent->icb.impUse))->uniqueID = (uint32)UniqueId;
    return;
} // end UDFSetFileUID()

/*
    This routine gets UniqueID field in (Ext)FileEntry
 */
__inline int64
UDFGetFileUID_(IN tag *FileEntry)
{
    uint16 Ident;

    Ident = FileEntry->tagIdent;
    if (Ident == TID_FILE_ENTRY)
    {
        PFILE_ENTRY fe = (PFILE_ENTRY)(FileEntry);
        return fe->uniqueID;
    }
    else if (Ident == TID_EXTENDED_FILE_ENTRY)
    {
        PEXTENDED_FILE_ENTRY fe = (PEXTENDED_FILE_ENTRY)(FileEntry);
        return fe->uniqueID;
    }
    return (-1);
} // end UDFGetFileUID()

int64
UDFGetFileUID(IN PUDF_FILE_INFO FileInfo)
{
    ValidateFileInfo(FileInfo);

    return UDFGetFileUID_(FileInfo->Dloc->FileEntry);
} // end UDFGetFileUID()

void
UDFChangeFileCounter(IN PVCB Vcb, IN BOOLEAN FileCounter, IN BOOLEAN Increase)
{
    uint32 *counter;

    counter = FileCounter ? &(Vcb->numFiles) : &(Vcb->numDirs);
    if (*counter == (ULONG)-1)
        return;
    if (Increase)
    {
        InterlockedIncrement((int32 *)counter);
    }
    else
    {
        InterlockedDecrement((int32 *)counter);
    }

} // end UDFChangeFileCounter()

void
UDFSetEntityID_imp_(IN EntityID *eID, IN uint8 *Str, IN uint32 Len)
{
    impIdentSuffix *iis;

    RtlZeroMemory(eID, sizeof(EntityID));
    RtlCopyMemory((int8 *)&(eID->ident), Str, min(Len, sizeof(eID->ident)));

    iis = (impIdentSuffix *)&(eID->identSuffix);
    iis->OSClass = UDF_OS_CLASS_WINNT;
    iis->OSIdent = UDF_OS_ID_WINNT;

} // end UDFSetEntityID_imp_()

void
UDFReadEntityID_Domain(PVCB Vcb, EntityID *eID)
{
    domainIdentSuffix *dis;

    dis = (domainIdentSuffix *)&(eID->identSuffix);

    UDFPrint(("UDF: Entity Id:\n"));
    UDFPrint(("flags: %x\n", eID->flags));
    UDFPrint(("ident[0]: %x\n", eID->ident[0]));
    UDFPrint(("ident[1]: %x\n", eID->ident[1]));
    UDFPrint(("ident[2]: %x\n", eID->ident[2]));
    UDFPrint(("ident[3]: %x\n", eID->ident[3]));
    UDFPrint(("UDF: Entity Id Domain:\n"));
    // Get current UDF revision
    Vcb->UdfRevision = max(dis->currentRev, Vcb->UdfRevision);
    UDFPrint(("Effective Revision: %x\n", Vcb->UdfRevision));
    if ((Vcb->NSRDesc & VRS_NSR02_FOUND) && (Vcb->NSRDesc & VRS_NSR03_FOUND))
    {
        if (Vcb->UdfRevision >= 0x200)
        {
            Vcb->NSRDesc = VRS_NSR03_FOUND;
        }
        else
        {
            Vcb->NSRDesc = VRS_NSR02_FOUND;
        }
    }

    // Get Read-Only flags

    if (FlagOn(dis->flags, ENTITYID_FLAGS_HARD_RO | ENTITYID_FLAGS_SOFT_RO))
    {

        Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
    }

} // end UDFReadEntityID_Domain()

/* The engine's byte-count interfaces are synchronous. Do not publish a
 * metadata generation on pending, short or over-reported completion. */
static NTSTATUS
UDFExactWriteStatus(NTSTATUS Status, SIZE_T Written, SIZE_T Expected)
{
    if (Status == STATUS_PENDING || (NT_SUCCESS(Status) && Written != Expected))
        return STATUS_IO_DEVICE_ERROR;
    return Status;
}

static NTSTATUS
UDFWriteFileData(IN PIRP_CONTEXT IrpContext,
                 IN PVCB Vcb,
                 IN PUDF_FILE_INFO FileInfo,
                 IN int64 Offset,
                 IN SIZE_T Length,
                 IN BOOLEAN Direct,
                 IN int8 *Buffer,
                 OUT PSIZE_T WrittenBytes);

#ifdef UDF_ALLOW_FRAG_AD
/* Keep an undo image for a write which fits in the existing recorded FE.
 * Use the ordinary allocation admission policy (a hypothetical full-sector
 * payload would need external growth) to exclude special media and COW.
 * This restores RAM only; an uncertain sector write must stop volume writes. */
static NTSTATUS
UDFTryWriteEmbeddedInPlace(PIRP_CONTEXT IrpContext, PVCB Vcb,
                           PUDF_FILE_INFO FileInfo, uint32 PartNum,
                           int64 Offset, SIZE_T Length, BOOLEAN Direct,
                           int8 *Buffer, PSIZE_T WrittenBytes, PBOOLEAN Handled)
{
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;
    PEXTENT_INFO Live = &Dloc->DataLoc;
    int64 End = Offset + (int64)Length;
    int64 OldLength = Live->Length;
    BOOLEAN OldModified = Live->Modified;
    BOOLEAN OldFeModified = !!(Dloc->FE_Flags & UDF_FE_FLAG_FE_MODIFIED);
    BOOLEAN Saved = FALSE, Committed = FALSE;
    int8 *Backup;
    NTSTATUS Status;

    *Handled = FALSE;
    if ((((PFILE_ENTRY)Dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK) != ICB_FLAG_AD_IN_ICB ||
        Dloc->DirIndex || UDFIsADirectory(FileInfo) || UDFIsAStream(FileInfo) ||
        Dloc->AllocLoc.Mapping || !Live->Mapping || !Dloc->FELoc.Mapping ||
        Live->Mapping == Dloc->FELoc.Mapping ||
        Live->Mapping[0].extLength != Vcb->SectorSize || Live->Mapping[1].extLength ||
        Dloc->FELoc.Mapping[0].extLength != Vcb->SectorSize || Dloc->FELoc.Mapping[1].extLength ||
        Live->Mapping[0].extLocation != Dloc->FELoc.Mapping[0].extLocation ||
        Dloc->FELoc.Offset || !Live->Offset || Live->Offset != Dloc->FileEntryLen ||
        Vcb->SectorShift >= 30 || Vcb->SectorSize != (1UL << Vcb->SectorShift) ||
        Live->Offset >= Vcb->SectorSize || OldLength < 0 ||
        OldLength > Vcb->SectorSize - Live->Offset || End > Vcb->SectorSize - Live->Offset ||
        UDFGetFileSize(FileInfo) != OldLength ||
        !UDFCanStageExtentGrowth(Vcb, PartNum, Vcb->SectorSize, FALSE, Live))
        return STATUS_SUCCESS;

    *Handled = TRUE;
    *WrittenBytes = 0;
    Status = UDFVolumeWriteFailureStatus(Vcb);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY)
        return STATUS_MEDIA_WRITE_PROTECTED;
    Backup = (int8 *)MyAllocatePool__(NonPagedPool, Vcb->SectorSize);
    if (!Backup)
        return STATUS_INSUFFICIENT_RESOURCES;

    _SEH2_TRY
    {
        RtlCopyMemory(Backup, Dloc->FileEntry, Vcb->SectorSize);
        Saved = TRUE;
        if (End > OldLength)
        {
            if (Offset > OldLength)
                RtlZeroMemory((int8 *)Dloc->FileEntry + Live->Offset + (SIZE_T)OldLength,
                              (SIZE_T)(Offset - OldLength));
            Live->Length = End;
            Live->Modified = TRUE;
            UDFSetFileSize(FileInfo, End);
        }
        Status = UDFWriteFileData(IrpContext, Vcb, FileInfo, Offset, Length,
                                  Direct, Buffer, WrittenBytes);
        Status = UDFExactWriteStatus(Status, *WrittenBytes, Length);
        if (NT_SUCCESS(Status))
            Committed = TRUE;
    }
    _SEH2_FINALLY
    {
        if (Saved && !Committed)
        {
            RtlCopyMemory(Dloc->FileEntry, Backup, Vcb->SectorSize);
            Live->Length = OldLength;
            Live->Modified = OldModified;
            if (OldFeModified)
                Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
            else
                Dloc->FE_Flags &= ~UDF_FE_FLAG_FE_MODIFIED;
            *WrittenBytes = 0;
            UDFCowFail(Vcb, _SEH2_AbnormalTermination() ? STATUS_IO_DEVICE_ERROR : Status);
        }
        MyFreePool__(Backup);
    }
    _SEH2_END;
    return Status;
}

/* On ordinary rewritable media the embedded FE remains the committed owner
 * until both writes have completed. Only the private external mapping may
 * be discarded on failure. Special media and COW retain their legacy path.
 * The caller holds the same file/directory serialization as UDFResizeExtent. */
static NTSTATUS
UDFTryWriteEmbeddedGrowth(PIRP_CONTEXT IrpContext, PVCB Vcb,
                          PUDF_FILE_INFO FileInfo, uint32 PartNum,
                          int64 Offset, SIZE_T Length, int8 *Buffer,
                          int8 *OldInIcb, PSIZE_T WrittenBytes,
                          PBOOLEAN Handled)
{
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;
    PFILE_ENTRY Fe = (PFILE_ENTRY)Dloc->FileEntry;
    PEXTENT_INFO Live = &Dloc->DataLoc;
    EXTENT_INFO Pending;
    PEXTENT_MAP OldMap = Live->Mapping;
    int64 Target = Offset + (int64)Length;
    NTSTATUS Status;
    SIZE_T Done = 0;
    BOOLEAN Converted = FALSE, Published = FALSE;

    *Handled = FALSE;
    if ((Fe->icbTag.flags & ICB_FLAG_ALLOC_MASK) != ICB_FLAG_AD_IN_ICB ||
        !OldMap || !Dloc->FELoc.Mapping || OldMap == Dloc->FELoc.Mapping ||
        OldMap[0].extLocation != Dloc->FELoc.Mapping[0].extLocation ||
        OldMap[0].extLength != Vcb->SectorSize || OldMap[1].extLength ||
        !Live->Offset || Live->Offset != Dloc->FileEntryLen ||
        Live->Offset >= Vcb->SectorSize || Live->Length < 0 ||
        Live->Length > Vcb->SectorSize - Live->Offset ||
        (Live->Length && !OldInIcb) || Dloc->AllocLoc.Mapping ||
        Vcb->SectorShift >= 30 || Vcb->SectorSize != (1UL << Vcb->SectorShift) ||
        Target > MAXLONGLONG - Vcb->SectorSize - Live->Offset ||
        !UDFCanStageExtentGrowth(Vcb, PartNum, Target, FALSE, Live))
        return STATUS_SUCCESS;

    *Handled = TRUE;
    *WrittenBytes = 0;
    Pending = *Live;
    Pending.Mapping = UDFExtentToMapping(OldMap);
    if (!Pending.Mapping)
        return STATUS_INSUFFICIENT_RESOURCES;

    _SEH2_TRY
    {
        /* Phase 80's admitted embedded resize replaces only the private
         * copy of the FE map; its reservation stays owned by FELoc. */
        UDFCheckSpaceAllocation(Vcb, 0, Pending.Mapping, AS_USED);
        if (!UDFCanStageExtentGrowth(Vcb, PartNum, Target, FALSE, &Pending))
        {
            Status = STATUS_CANT_WAIT;
            goto done;
        }
        Status = UDFGrowOrdinaryExtent(IrpContext, Vcb, PartNum, Target, FALSE, &Pending);
        if (Status == STATUS_PENDING)
        {
            Status = STATUS_IO_DEVICE_ERROR;
            UDFCowFail(Vcb, Status);
        }
        if (!NT_SUCCESS(Status))
            goto done;
        if (!Pending.Mapping || Pending.Offset || Pending.Length != Target)
        {
            Status = STATUS_FILE_CORRUPT_ERROR;
            UDFCowFail(Vcb, Status);
            goto done;
        }
        Converted = TRUE;
        if (Live->Length)
        {
            Status = UDFWriteExtent(IrpContext, Vcb, &Pending, 0,
                                     (SIZE_T)Live->Length, FALSE, OldInIcb, &Done);
            Status = UDFExactWriteStatus(Status, Done, (SIZE_T)Live->Length);
            if (!NT_SUCCESS(Status))
                goto rollback;
        }
        Done = 0;
        Status = UDFWriteExtent(IrpContext, Vcb, &Pending, Offset, Length,
                                 FALSE, Buffer, &Done);
        Status = UDFExactWriteStatus(Status, Done, Length);
        if (!NT_SUCCESS(Status))
            goto rollback;
        Status = UDFVolumeWriteFailureStatus(Vcb);
        if (!NT_SUCCESS(Status) || (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
        {
            if (NT_SUCCESS(Status))
                Status = STATUS_MEDIA_WRITE_PROTECTED;
            goto rollback;
        }

        /* No fallible I/O between these publications. The old FE payload
         * remains intact on disk until the normal FE flush. */
        UDFCowDataHintInvalidate(Dloc);
        *Live = Pending;
        Pending.Mapping = NULL;
        Published = TRUE;
        Fe->icbTag.flags &= ~ICB_FLAG_ALLOC_MASK;
        Fe->icbTag.flags |= ICB_FLAG_AD_SHORT;
        if (FileInfo->Fcb)
            FileInfo->Fcb->FcbState &= ~UDF_FCB_EMBEDDED_DATA;
        UDFSetFileSize(FileInfo, Target);
        Live->Modified = TRUE;
        *WrittenBytes = Length;
        Status = STATUS_SUCCESS;
        goto done;

    rollback:
        /* Returned failures in this ordinary path have no published ADs.
         * Do not reuse a reservation after ambiguous completion or when
         * another failure has already stopped volume writes. */
        if (Status != STATUS_IO_DEVICE_ERROR && Status != STATUS_FILE_CORRUPT_ERROR &&
            !(Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY) &&
            NT_SUCCESS(UDFVolumeWriteFailureStatus(Vcb)))
        {
            UDFMarkSpaceAsXXX(Vcb, 0, Pending.Mapping, AS_DISCARDED);
            if ((Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY) ||
                !NT_SUCCESS(UDFVolumeWriteFailureStatus(Vcb)))
                UDFCowFail(Vcb, Status);
        }
        else
            UDFCowFail(Vcb, Status);
    done:;
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination() && Converted)
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        if (Published)
            MyFreePool__(OldMap);
        if (Pending.Mapping)
            MyFreePool__(Pending.Mapping);
    }
    _SEH2_END;
    return Status;
}
#endif

/*
    This routine writes data to file & increases it if necessary.
    In case of increasing AllocDescs will be rebuilt & flushed to disc
    (via driver's cache, of cource). Free space map will be updated only
    durring global media flush.
 */
NTSTATUS
UDFWriteFile__(IN PIRP_CONTEXT IrpContext,
               IN PVCB Vcb,
               IN PUDF_FILE_INFO FileInfo,
               IN int64 Offset,
               IN SIZE_T Length,
               IN BOOLEAN Direct,
               IN int8 *Buffer,
               OUT PSIZE_T WrittenBytes)
{
    int64 t, elen;
    NTSTATUS status;
    int8 *OldInIcb = NULL;
    EXTENT_MAP OriginalInIcbMap = {0};
    uint32 OriginalInIcbOffset = 0;
    BOOLEAN SingleInIcbMap = FALSE;
    SIZE_T _WrittenBytes = 0;
    PUDF_DATALOC_INFO Dloc;
    // unwind staff
    BOOLEAN WasInIcb = FALSE;
    uint64 OldLen;

    //    ASSERT(FileInfo->RefCount >= 1);

    if (!WrittenBytes)
        return STATUS_INVALID_PARAMETER;
    *WrittenBytes = 0;
    if ((Length && !Buffer) || Offset < 0 ||
        (ULONGLONG)Length > (ULONGLONG)(MAXLONGLONG - Offset))
        return STATUS_INVALID_PARAMETER;
    ValidateFileInfo(FileInfo);
    Dloc = FileInfo->Dloc;
    ASSERT(Dloc->FELoc.Mapping[0].extLocation);
    uint32 PartNum = UDFGetRefPartNumByPhysLba(Vcb, Dloc->FELoc.Mapping[0].extLocation);
    uint32 DataPartNum = PartNum;
    if (Vcb->MetadataFileInfo && PartNum == Vcb->MetadataRef && !UDFIsADirectory(FileInfo))
        DataPartNum = Vcb->MetadataPhysRef;

    {
        BOOLEAN handled;
        status = UDFTryDirectoryAppend(IrpContext,
                                       Vcb,
                                       FileInfo,
                                       Offset,
                                       Length,
                                       Direct,
                                       Buffer,
                                       WrittenBytes,
                                       &handled);
        if (status == STATUS_PENDING || handled)
            return UDFExactWriteStatus(status, *WrittenBytes, Length);
        if (!NT_SUCCESS(status))
            return status;
    }

    AdPrint(("UDFWriteFile__ FE %x, FileInfo %x, ExtInfo %x, Mapping %x\n",
             Dloc->FELoc.Mapping[0].extLocation,
             FileInfo,
             &(Dloc->DataLoc),
             Dloc->DataLoc.Mapping));

    t = Offset + (int64)Length;
#ifdef UDF_ALLOW_FRAG_AD
    if (DataPartNum == PartNum)
    {
        BOOLEAN Handled;
        status = UDFTryWriteEmbeddedInPlace(IrpContext, Vcb, FileInfo, PartNum,
                                            Offset, Length, Direct, Buffer,
                                            WrittenBytes, &Handled);
        if (Handled || !NT_SUCCESS(status))
            return status;
    }
#endif
    //    UDFUpdateModifyTime(Vcb, FileInfo);
    if (t <= Dloc->DataLoc.Length)
    {
        // write Alloc-Rec area
        ExtPrint(("  WAlloc-Rec: %I64x <= %I64x\n", t, Dloc->DataLoc.Length));
        status = UDFWriteFileData(IrpContext,
                                  Vcb,
                                  FileInfo,
                                  Offset,
                                  Length,
                                  Direct,
                                  Buffer,
                                  WrittenBytes);
        return status;
    }
    elen = UDFGetExtentLength(Dloc->DataLoc.Mapping);
    ExtPrint(("  DataLoc Offs %x, Len %I64x\n", Dloc->DataLoc.Offset, Dloc->DataLoc.Length));
    if (t <= (elen - Dloc->DataLoc.Offset))
    {
        // write Alloc-Not-Rec area
        ExtPrint(("  WAlloc-Not-Rec: %I64x <= %I64x (%I64x - %I64x)\n",
                  t,
                  elen - Dloc->DataLoc.Offset - Dloc->DataLoc.Length,
                  elen - Dloc->DataLoc.Offset,
                  Dloc->DataLoc.Length));
        UDFSetFileSize(FileInfo, t);
        Dloc->DataLoc.Modified = TRUE;
        Dloc->DataLoc.Length = t;
        _SEH2_TRY
        {
            status = UDFWriteFileData(IrpContext, Vcb, FileInfo, Offset, Length,
                                      Direct, Buffer, WrittenBytes);
            if (!NT_SUCCESS(status))
                UDFCowFail(Vcb, status); // FE/data may have been partially written
        }
        _SEH2_FINALLY
        {
            if (_SEH2_AbnormalTermination())
                UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        }
        _SEH2_END;
        return status;
    }
    // We should not get here if Direct=TRUE
    if (Direct)
        return STATUS_INVALID_PARAMETER;
    OldLen = Dloc->DataLoc.Length;
    if ((((PFILE_ENTRY)Dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK) ==
        ICB_FLAG_AD_IN_ICB &&
        (Dloc->DataLoc.Offset >= Vcb->SectorSize ||
         OldLen > Vcb->SectorSize - Dloc->DataLoc.Offset))
        return STATUS_FILE_CORRUPT_ERROR;
    /* A failed resize may temporarily replace the in-ICB data offset with
     * SectorSize before allocating anything. Remember the ordinary single-FE
     * mapping so an unchanged allocation can be restored without disk I/O. */
    if (Dloc->DataLoc.Offset && Dloc->DataLoc.Mapping &&
        Dloc->DataLoc.Mapping[0].extLength && !Dloc->DataLoc.Mapping[1].extLength)
    {
        OriginalInIcbMap = Dloc->DataLoc.Mapping[0];
        OriginalInIcbOffset = Dloc->DataLoc.Offset;
        SingleInIcbMap = TRUE;
    }
    if (Dloc->DataLoc.Offset && Dloc->DataLoc.Length)
    {
        // read in-icb data. it'll be replaced after resize
        ExtPrint(("  read in-icb data\n"));
        OldInIcb = (int8 *)MyAllocatePool__(NonPagedPool, (uint32)(Dloc->DataLoc.Length));
        if (!OldInIcb)
            return STATUS_INSUFFICIENT_RESOURCES;
        _SEH2_TRY
        {
            status = UDFReadFile__(IrpContext, Vcb, FileInfo, 0, (uint32)OldLen, FALSE, OldInIcb);
        }
        _SEH2_FINALLY
        {
            if (_SEH2_AbnormalTermination())
                MyFreePool__(OldInIcb);
        }
        _SEH2_END;
        if (status == STATUS_PENDING)
            status = STATUS_IO_DEVICE_ERROR;
        if (!NT_SUCCESS(status))
        {
            MyFreePool__(OldInIcb);
            return status;
        }
    }
#ifdef UDF_ALLOW_FRAG_AD
    if (DataPartNum == PartNum)
    {
        BOOLEAN Handled = FALSE;
        _SEH2_TRY
        {
            status = UDFTryWriteEmbeddedGrowth(IrpContext, Vcb, FileInfo, PartNum,
                                               Offset, Length, Buffer, OldInIcb,
                                               WrittenBytes, &Handled);
        }
        _SEH2_FINALLY
        {
            if ((Handled || _SEH2_AbnormalTermination()) && OldInIcb)
                MyFreePool__(OldInIcb);
        }
        _SEH2_END;
        if (Handled)
            return status;
    }
#endif
    // init Alloc mode
    ExtPrint(("  init Alloc mode\n"));
    if ((((PFILE_ENTRY)(Dloc->FileEntry))->icbTag.flags & ICB_FLAG_ALLOC_MASK) ==
        ICB_FLAG_AD_IN_ICB)
    {
        ((PFILE_ENTRY)(Dloc->FileEntry))->icbTag.flags &= ~ICB_FLAG_ALLOC_MASK;
        ((PFILE_ENTRY)(Dloc->FileEntry))->icbTag.flags |=
            (DataPartNum == PartNum) ? ICB_FLAG_AD_SHORT : ICB_FLAG_AD_LONG;
        WasInIcb = TRUE;
        // Clear embedded data flag since file is no longer in ICB mode
        // Fcb may be NULL during directory operations (FCB not yet created)
        if (FileInfo->Fcb)
        {
            FileInfo->Fcb->FcbState &= ~UDF_FCB_EMBEDDED_DATA;
        }
    }
    // increase extent
    ExtPrint(("  %s %s %s\n",
              UDFIsADirectory(FileInfo) ? "DIR" : "FILE",
              WasInIcb ? "In-Icb" : "",
              Vcb->LowFreeSpace ? "LowSpace" : ""));
    UDFCowDataHintInvalidate(Dloc);
    _SEH2_TRY
    {
        status = UDFResizeExtent(IrpContext, Vcb, DataPartNum, t, FALSE, &(Dloc->DataLoc));
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination())
        {
            if (OldInIcb)
                MyFreePool__(OldInIcb);
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        }
    }
    _SEH2_END;
    if (status == STATUS_PENDING)
        status = STATUS_IO_DEVICE_ERROR;
    ExtPrint(("  DataLoc Offs %x, Len %I64x\n", Dloc->DataLoc.Offset, Dloc->DataLoc.Length));
    AdPrint(("UDFWriteFile__ (2) FileInfo %x, ExtInfo %x, Mapping %x\n",
             FileInfo,
             &(Dloc->DataLoc),
             Dloc->DataLoc.Mapping));
    if (!NT_SUCCESS(status))
    {
        if (WasInIcb && SingleInIcbMap && Dloc->DataLoc.Mapping &&
            Dloc->DataLoc.Mapping[0].extLength == OriginalInIcbMap.extLength &&
            Dloc->DataLoc.Mapping[0].extLocation == OriginalInIcbMap.extLocation &&
            !Dloc->DataLoc.Mapping[1].extLength && Dloc->DataLoc.Length == (int64)OldLen)
        {
            Dloc->DataLoc.Offset = OriginalInIcbOffset;
            ((PFILE_ENTRY)(Dloc->FileEntry))->icbTag.flags &= ~ICB_FLAG_ALLOC_MASK;
            ((PFILE_ENTRY)(Dloc->FileEntry))->icbTag.flags |= ICB_FLAG_AD_IN_ICB;
            if (FileInfo->Fcb)
                FileInfo->Fcb->FcbState |= UDF_FCB_EMBEDDED_DATA;
            if (OldInIcb)
                MyFreePool__(OldInIcb);
            return status;
        }
        // rollback
        ExtPrint(("  err -> rollback\n"));
        if (WasInIcb || OldInIcb)
        {
            /* A partially converted map cannot safely be relabelled as an
             * embedded FE or replayed through the simulated data offset.
             * Preserve allocation ownership and fail the volume closed. */
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
            if (OldInIcb)
                MyFreePool__(OldInIcb);
            return status;
        }
        if ((int64)OldLen != Dloc->DataLoc.Length)
        {
            // restore file size
            AdPrint(("  restore alloc\n"));
            FileInfo->Dloc->DataLoc.Flags |= EXTENT_FLAG_CUT_PREALLOCATED;
            UDFCowDataHintInvalidate(Dloc);
            if (!NT_SUCCESS(UDFResizeExtent(IrpContext, Vcb, DataPartNum, OldLen,
                                              FALSE, &Dloc->DataLoc)))
                Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
            FileInfo->Dloc->DataLoc.Flags &= ~EXTENT_FLAG_CUT_PREALLOCATED;
        }
        return status;
    }
    if (OldInIcb)
    {
        // replace data from ICB (if any) & free buffer
        ExtPrint(("  write old in-icd data\n"));
        _SEH2_TRY
        {
            status = UDFWriteFileData(IrpContext, Vcb, FileInfo, 0, (uint32)OldLen,
                                      FALSE, OldInIcb, &_WrittenBytes);
            status = UDFExactWriteStatus(status, _WrittenBytes, (SIZE_T)OldLen);
            if (!NT_SUCCESS(status))
                UDFCowFail(Vcb, status);
        }
        _SEH2_FINALLY
        {
            MyFreePool__(OldInIcb);
            if (_SEH2_AbnormalTermination())
                UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        }
        _SEH2_END;
        if (!NT_SUCCESS(status))
            return status;
    }
    // ufff...
    // & now we'll write out data to well prepared extent...
    // ... like all normal people do...
    ExtPrint(("  write user data\n"));
    _SEH2_TRY
    {
        status = UDFWriteFileData(IrpContext, Vcb, FileInfo, Offset, Length,
                                  FALSE, Buffer, WrittenBytes);
        if (!NT_SUCCESS(status))
            UDFCowFail(Vcb, status); // allocation has already changed
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination())
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
    }
    _SEH2_END;
    if (!NT_SUCCESS(status))
        return status;
    UDFSetFileSize(FileInfo, t);
    Dloc->DataLoc.Modified = TRUE;
    ASSERT(UDFGetFileSize(FileInfo) <= UDFGetExtentLength(FileInfo->Dloc->DataLoc.Mapping));
    return STATUS_SUCCESS;
} // end UDFWriteFile__()

/* Keep the disk's prepared FREE generation visible across ordinary bitmap
 * writeback while a deleted file's FCB still pins its RAM allocation.  The
 * BitMapResource protects this list and every bitmap serialization below. */
NTSTATUS
UDFOverlayDeletePrefreePhysical(PVCB Vcb, int8 *Unallocated, int8 *Freed, uint32 BitCount)
{
    PUDF_DELETE_PREFREE record;
    uint32 i, j;
    for (record = Vcb->DeletePrefreeList; record; record = record->Next)
    {
        for (i = 0; i < record->RangeCount; ++i)
        {
            PUDF_DELETE_PREFREE_RANGE range = &record->Ranges[i];
            if (range->Metadata)
                continue;
            if (range->FirstBit >= BitCount || range->BitCount > BitCount - range->FirstBit)
                return STATUS_FILE_CORRUPT_ERROR;
            for (j = 0; j < range->BitCount; ++j)
            {
                if (Unallocated)
                    UDFSetFreeBit(Unallocated, range->FirstBit + j);
                if (Freed)
                    UDFSetFreeBit(Freed, range->FirstBit + j);
            }
        }
    }
    return STATUS_SUCCESS;
}

NTSTATUS
UDFOverlayDeletePrefreeMetadata(PVCB Vcb, int8 *Bitmap, uint32 BitCount)
{
    PUDF_DELETE_PREFREE record;
    uint32 i, j;
    for (record = Vcb->DeletePrefreeList; record; record = record->Next)
    {
        for (i = 0; i < record->RangeCount; ++i)
        {
            PUDF_DELETE_PREFREE_RANGE range = &record->Ranges[i];
            if (!range->Metadata)
                continue;
            if (range->FirstBit >= BitCount || range->BitCount > BitCount - range->FirstBit)
                return STATUS_FILE_CORRUPT_ERROR;
            for (j = 0; j < range->BitCount; ++j)
                Bitmap[(range->FirstBit + j) >> 3] |= (int8)(1U << ((range->FirstBit + j) & 7));
        }
    }
    return STATUS_SUCCESS;
}

static VOID
UDFDetachDeletePrefree(PVCB Vcb, PUDF_DATALOC_INFO Dloc)
{
    PUDF_DELETE_PREFREE *cursor = &Vcb->DeletePrefreeList;
    PUDF_DELETE_PREFREE record = Dloc->DeletePrefree;
    if (!record)
        return;
    while (*cursor && *cursor != record)
        cursor = &(*cursor)->Next;
    ASSERT(*cursor == record && Vcb->DeletePrefreeCount);
    if (*cursor == record)
    {
        *cursor = record->Next;
        Vcb->DeletePrefreeCount--;
    }
    Dloc->DeletePrefree = NULL;
    MyFreePool__(record);
}

VOID
UDFAbandonDeletePrefreeDloc(PVCB Vcb, PUDF_DATALOC_INFO Dloc)
{
    if (!Dloc || !Dloc->DeletePrefree)
        return;
    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    if (Dloc->DeletePrefree)
    {
        /* An unexpected teardown must not leave a VCB list pointing at a
         * freed Dloc or resume allocation from an uncommitted generation. */
        Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
        UDFDetachDeletePrefree(Vcb, Dloc);
    }
    UDFReleaseResource(&(Vcb->BitMapResource1));
}

VOID
UDFReleaseDeletePrefreeRecords(PVCB Vcb)
{
    PUDF_DELETE_PREFREE record, next;
    /* Mount can call VCB cleanup before the bitmap resource exists.  A
     * prefree record is created only after a successful writable mount. */
    if (!Vcb->DeletePrefreeList)
        return;
    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    _SEH2_TRY
    {
        record = Vcb->DeletePrefreeList;
        Vcb->DeletePrefreeList = NULL;
        Vcb->DeletePrefreeCount = 0;
        while (record)
        {
            next = record->Next;
            if (record->Dloc && record->Dloc->DeletePrefree == record)
                record->Dloc->DeletePrefree = NULL;
            MyFreePool__(record);
            record = next;
        }
    }
    _SEH2_FINALLY
    {
        UDFReleaseResource(&(Vcb->BitMapResource1));
    }
    _SEH2_END;
}

static BOOLEAN
UDFDeleteRangeOverlapsMap(PEXTENT_MAP Map, uint32 Lba, uint32 Blocks)
{
    uint32 i;
    uint64 first = Lba, end = first + Blocks;
    for (i = 0; Map && i < 4096 && (Map[i].extLength & UDF_EXTENT_LENGTH_MASK); ++i)
    {
        uint32 bytes = Map[i].extLength & UDF_EXTENT_LENGTH_MASK;
        uint64 mapFirst = Map[i].extLocation;
        uint64 mapEnd = mapFirst + ((uint64)bytes + 511) / 512;
        if ((Map[i].extLength >> 30) != EXTENT_NOT_RECORDED_NOT_ALLOCATED && first < mapEnd &&
            mapFirst < end)
            return TRUE;
    }
    return i == 4096;
}

/* Only the exact dense, 512-byte, external-SBD case is prepared here. Other
 * layouts retain the older delete path and still fail closed at recovery if
 * a cut exposes an orphan; they are not claimed as crash-safe by this patch. */
static NTSTATUS
UDFBuildDeletePrefree(PVCB Vcb,
                      PUDF_FILE_INFO FileInfo,
                      PUDF_DELETE_PREFREE *Prepared,
                      uint32 *PhysicalBitmapLba,
                      uint32 *MetadataBitmapLba)
{
    PUDF_DATALOC_INFO dloc = FileInfo->Dloc;
    PEXTENT_MAP map, alloc, feMap, bitmapMap;
    PUDF_DELETE_PREFREE record;
    uint32 i, count = 1, feLba, metadataLbn, partRoot, blocks;
    SIZE_T bytes;
    BOOLEAN embedded;

    *Prepared = NULL;
    if (Vcb->Cow || Vcb->CDR_Mode || Vcb->BitmapFcb || Vcb->SectorSize != 512 ||
        !Vcb->FSBM_Bitmap || !Vcb->FSBM_OldBitmap || !Vcb->MetadataBitmap ||
        !Vcb->MetadataFileInfo || !Vcb->MetadataBitmapFileInfo || !dloc || dloc->DeletePrefree ||
        !Vcb->PartitionMaps || !Vcb->FSBM_ByteCount || Vcb->MetadataPhysRef != 0 ||
        Vcb->Partitions[0].PartitionType == UDF_METADATA_MAP25 ||
        Vcb->Partitions[0].UspaceBitmap == 0xFFFFFFFF ||
        Vcb->Partitions[0].UspaceBitmap >= Vcb->Partitions[0].PartitionLen)
        return STATUS_NOT_SUPPORTED;
    partRoot = Vcb->Partitions[0].PartitionRoot;
    feMap = dloc->FELoc.Mapping;
    if (!feMap || feMap[0].extLength != 512 || (feMap[1].extLength & UDF_EXTENT_LENGTH_MASK))
        return STATUS_NOT_SUPPORTED;
    feLba = feMap[0].extLocation;
    embedded = dloc->DataLoc.Offset != 0;
    if (embedded)
    {
        /* In-ICB data occupies the FE sector itself.  Only its metadata
         * bitmap bit is released; it has no separate physical data blocks.
         * Reject a transition or extra allocation extent that this bounded
         * transaction cannot describe. */
        map = dloc->DataLoc.Mapping;
        if (!dloc->FileEntry || !map || dloc->DataLoc.Offset != dloc->FileEntryLen ||
            dloc->DataLoc.Length < 0 ||
            (uint64)dloc->DataLoc.Offset + (uint64)dloc->DataLoc.Length > Vcb->SectorSize ||
            (((PFILE_ENTRY)dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK) !=
                ICB_FLAG_AD_IN_ICB ||
            dloc->AllocLoc.Mapping || dloc->AllocLoc.Length || map[0].extLocation != feLba ||
            map[0].extLength != 512 || (map[1].extLength & UDF_EXTENT_LENGTH_MASK))
            return STATUS_NOT_SUPPORTED;
    }
    metadataLbn = UDFPhysLbaToMetadata(Vcb, feLba);
    if (metadataLbn == LBA_OUT_OF_EXTENT || metadataLbn >= Vcb->MetadataBitCount ||
        UDFMetadataLbaToPhys(Vcb, metadataLbn, NULL) != feLba)
        return STATUS_NOT_SUPPORTED;

    bitmapMap = Vcb->MetadataBitmapFileInfo->Dloc->DataLoc.Mapping;
    if (Vcb->MetadataBitmapFileInfo->Dloc->DataLoc.Offset || !bitmapMap ||
        (bitmapMap[0].extLength >> 30) != EXTENT_RECORDED_ALLOCATED ||
        (bitmapMap[0].extLength & UDF_EXTENT_LENGTH_MASK) <
            sizeof(SPACE_BITMAP_DESC) + Vcb->MetadataBitmapByteCount ||
        (bitmapMap[1].extLength & UDF_EXTENT_LENGTH_MASK))
        return STATUS_NOT_SUPPORTED;
    *PhysicalBitmapLba = partRoot + Vcb->Partitions[0].UspaceBitmap;
    if (Vcb->FSBM_ByteCount > Vcb->Partitions[0].PartitionLen * 512ULL ||
        (uint64)Vcb->Partitions[0].UspaceBitmap +
                ((uint64)sizeof(SPACE_BITMAP_DESC) + Vcb->FSBM_ByteCount + 511) / 512 >
            Vcb->Partitions[0].PartitionLen)
        return STATUS_NOT_SUPPORTED;
    *MetadataBitmapLba = bitmapMap[0].extLocation;
    if (UDFPhysLbaToMetadata(Vcb, *MetadataBitmapLba) != LBA_OUT_OF_EXTENT)
        return STATUS_NOT_SUPPORTED;

    alloc = dloc->AllocLoc.Mapping;
    for (i = 0; alloc && i < 4096 && (alloc[i].extLength & UDF_EXTENT_LENGTH_MASK); ++i)
    {
        if ((alloc[i].extLength >> 30) != EXTENT_NOT_RECORDED_NOT_ALLOCATED &&
            (alloc[i].extLocation != feLba || (alloc[i].extLength & UDF_EXTENT_LENGTH_MASK) > 512))
            return STATUS_NOT_SUPPORTED;
    }
    if (i == 4096)
        return STATUS_NOT_SUPPORTED;
    map = embedded ? NULL : dloc->DataLoc.Mapping;
    for (i = 0; map && i < 4096 && (map[i].extLength & UDF_EXTENT_LENGTH_MASK); ++i)
    {
        uint32 length = map[i].extLength & UDF_EXTENT_LENGTH_MASK;
        uint32 kind = map[i].extLength >> 30;
        if (kind == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
            continue;
        if (kind != EXTENT_RECORDED_ALLOCATED && kind != EXTENT_NOT_RECORDED_ALLOCATED)
            return STATUS_NOT_SUPPORTED;
        blocks = (length + 511) / 512;
        if (!blocks || !map[i].extLocation || map[i].extLocation < partRoot ||
            map[i].extLocation - partRoot >= Vcb->FSBM_BitCount ||
            blocks > Vcb->FSBM_BitCount - (map[i].extLocation - partRoot) ||
            UDFDeleteRangeOverlapsMap(Vcb->MetadataFileInfo->Dloc->DataLoc.Mapping,
                                      map[i].extLocation,
                                      blocks) ||
            (Vcb->MetadataMirrorFileInfo &&
             UDFDeleteRangeOverlapsMap(Vcb->MetadataMirrorFileInfo->Dloc->DataLoc.Mapping,
                                       map[i].extLocation,
                                       blocks)))
            return STATUS_NOT_SUPPORTED;
        count++;
    }
    if (i == 4096)
        return STATUS_NOT_SUPPORTED;
    bytes = sizeof(UDF_DELETE_PREFREE) + (SIZE_T)(count - 1) * sizeof(UDF_DELETE_PREFREE_RANGE);
    record = (PUDF_DELETE_PREFREE)MyAllocatePool__(NonPagedPool, bytes);
    if (!record)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(record, bytes);
    record->Dloc = dloc;
    record->Ranges[0].FirstBit = metadataLbn;
    record->Ranges[0].BitCount = 1;
    record->Ranges[0].Metadata = TRUE;
    record->RangeCount = 1;
    for (i = 0; map && (map[i].extLength & UDF_EXTENT_LENGTH_MASK); ++i)
    {
        uint32 length = map[i].extLength & UDF_EXTENT_LENGTH_MASK;
        if ((map[i].extLength >> 30) == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
            continue;
        record->Ranges[record->RangeCount].FirstBit = map[i].extLocation - partRoot;
        record->Ranges[record->RangeCount].BitCount = (length + 511) / 512;
        record->RangeCount++;
    }
    ASSERT(record->RangeCount == count);
    *Prepared = record;
    return STATUS_SUCCESS;
}

static NTSTATUS
UDFValidateDeletePrefreeBitmaps(PIRP_CONTEXT IrpContext,
                                PVCB Vcb,
                                uint32 PhysicalLba,
                                uint32 MetadataLba,
                                int8 *Sector)
{
    PSPACE_BITMAP_DESC desc;
    uint16 ident;
    NTSTATUS status;
    status = UDFReadTagged(IrpContext,
                           Vcb,
                           Sector,
                           PhysicalLba,
                           Vcb->Partitions[0].UspaceBitmap,
                           &ident);
    if (!NT_SUCCESS(status))
        return status;
    desc = (PSPACE_BITMAP_DESC)Sector;
    if (ident != TID_SPACE_BITMAP_DESC ||
        desc->descTag.descCRCLength > sizeof(SPACE_BITMAP_DESC) - sizeof(tag) ||
        desc->numOfBits != Vcb->FSBM_BitCount || desc->numOfBytes < Vcb->FSBM_ByteCount)
        return STATUS_NOT_SUPPORTED;
    status = UDFReadTagged(IrpContext,
                           Vcb,
                           Sector,
                           MetadataLba,
                           UDFPhysLbaToPart(Vcb, Vcb->MetadataPhysRef, MetadataLba),
                           &ident);
    if (!NT_SUCCESS(status))
        return status;
    desc = (PSPACE_BITMAP_DESC)Sector;
    if (ident != TID_SPACE_BITMAP_DESC ||
        desc->descTag.descCRCLength > sizeof(SPACE_BITMAP_DESC) - sizeof(tag) ||
        desc->numOfBits != Vcb->MetadataBitCount || desc->numOfBytes < Vcb->MetadataBitmapByteCount)
        return STATUS_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

static NTSTATUS
UDFWriteDeletePrefreeBitmaps(PIRP_CONTEXT IrpContext,
                             PVCB Vcb,
                             PUDF_DELETE_PREFREE Record,
                             uint32 PhysicalLba,
                             uint32 MetadataLba,
                             int8 *Sector,
                             PBOOLEAN PossiblyModified)
{
    uint32 i;
    for (i = 0; i < Record->RangeCount; ++i)
    {
        PUDF_DELETE_PREFREE_RANGE range = &Record->Ranges[i];
        uint32 bit = range->FirstBit, left = range->BitCount;
        uint32 base = range->Metadata ? MetadataLba : PhysicalLba;
        while (left)
        {
            uint32 byteOffset = sizeof(SPACE_BITMAP_DESC) + (bit >> 3);
            uint32 sectorOffset = byteOffset % 512;
            uint32 bits = min(left, (512 - sectorOffset) * 8 - (bit & 7));
            uint32 j;
            SIZE_T written = 0;
            BOOLEAN changed = FALSE;
            NTSTATUS status =
                UDFReadSectors(IrpContext, Vcb, FALSE, base + byteOffset / 512, 1, FALSE, Sector);
            if (!NT_SUCCESS(status))
                return status;
            for (j = 0; j < bits; ++j)
            {
                uint32 current = bit + j;
                uint8 *byte = (uint8 *)Sector + (sizeof(SPACE_BITMAP_DESC) + (current >> 3)) % 512;
                uint8 mask = (uint8)(1U << (current & 7));
                /* The RAM allocator must still reserve every target bit.
                 * A freshly allocated block may have a durable FE before
                 * its bitmap generation is published. Accept an on-disk
                 * FREE bit only if this exact bit has an unflushed allocation
                 * recorded under BitMapResource1; unrelated dirty bits do
                 * not establish provenance. */
                if (range->Metadata)
                {
                    if (current >= Vcb->MetadataBitCount || !Vcb->MetadataBitmap ||
                        !Vcb->MetadataPendingAlloc || UDFGetFreeBit(Vcb->MetadataBitmap, current))
                        return STATUS_FILE_CORRUPT_ERROR;
                    if (*byte & mask)
                    {
                        if (!(Vcb->MetadataPendingAlloc[current >> 3] & mask))
                            return STATUS_FILE_CORRUPT_ERROR;
                        continue;
                    }
                }
                else
                {
                    if (current >= Vcb->FSBM_BitCount || !Vcb->FSBM_Bitmap ||
                        !Vcb->FSBM_OldBitmap || UDFGetFreeBit(Vcb->FSBM_Bitmap, current))
                        return STATUS_FILE_CORRUPT_ERROR;
                    if (*byte & mask)
                    {
                        if (!UDFGetFreeBit(Vcb->FSBM_OldBitmap, current))
                            return STATUS_FILE_CORRUPT_ERROR;
                        continue;
                    }
                }
                *byte |= mask;
                changed = TRUE;
            }
            if (changed)
            {
                *PossiblyModified = TRUE;
                status = UDFWriteSectors(IrpContext,
                                         Vcb,
                                         FALSE,
                                         base + byteOffset / 512,
                                         1,
                                         FALSE,
                                         Sector,
                                         &written);
                if (!NT_SUCCESS(status))
                    return status;
                if (written != 512)
                    return STATUS_IO_DEVICE_ERROR;
            }
            bit += bits;
            left -= bits;
        }
    }
    return STATUS_SUCCESS;
}

static VOID
UDFReleasePrefreedAllocation(PVCB Vcb, PUDF_FILE_INFO DirInfo, PUDF_FILE_INFO FileInfo)
{
    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    _SEH2_TRY
    {
        UDFFreeFileAllocation(Vcb, DirInfo, FileInfo);
        UDFDetachDeletePrefree(Vcb, FileInfo->Dloc);
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination())
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
        UDFReleaseResource(&(Vcb->BitMapResource1));
    }
    _SEH2_END;
}

/* The directory transaction is deliberately narrower than the ordinary-file
 * one: its parent FE and child FID must be distinct, mirrored 512-byte
 * sectors.  Recovery must be able to identify either copy after a cut. */
static BOOLEAN
UDFDeleteHasIndependentMetadataMirror(PVCB Vcb, uint32 MainLba)
{
    PEXTENT_MAP mirror;
    uint32 lbn, mirrorLba, flags;
    SIZE_T available;

    if (!(Vcb->MetadataFlags & UDF_METADATA_DUPLICATED) || !Vcb->MetadataMirrorFileInfo ||
        !Vcb->MetadataMirrorFileInfo->Dloc ||
        !(mirror = Vcb->MetadataMirrorFileInfo->Dloc->DataLoc.Mapping))
        return FALSE;
    lbn = UDFPhysLbaToMetadata(Vcb, MainLba);
    if (lbn == LBA_OUT_OF_EXTENT || lbn >= Vcb->MetadataBitCount ||
        UDFMetadataLbaToPhys(Vcb, lbn, NULL) != MainLba)
        return FALSE;
    mirrorLba =
        UDFExtentOffsetToLba(Vcb, mirror, ((int64)lbn) << 9, NULL, &available, &flags, NULL);
    return mirrorLba != LBA_OUT_OF_EXTENT && mirrorLba != MainLba &&
           flags == EXTENT_RECORDED_ALLOCATED && available >= 512;
}

static BOOLEAN
UDFDeleteParentHasOtherDirtyFid(PDIR_INDEX_HDR Index, uint_di Target)
{
    PDIR_INDEX_ITEM item;
    uint_di i;
    for (i = 2; (item = UDFDirIndex(Index, i)); ++i)
        if (i != Target && (item->FI_Flags & UDF_FI_FLAG_FI_MODIFIED))
            return TRUE;
    return FALSE;
}

/* A single empty, inline directory has only its FE metadata bit to release.
 * Keep that bit free on disk but reserved in RAM until the parent FE and FID
 * have both passed lower-device barriers.  On any uncertain write, retain
 * OPEN LVID and make this mount read-only; the bounded recovery graph decides
 * whether another mount can safely roll the transaction forward. */
static NTSTATUS
UDFTryPreparedEmptyDirectoryUnlink(PIRP_CONTEXT IrpContext,
                                   PVCB Vcb,
                                   PUDF_FILE_INFO FileInfo,
                                   PBOOLEAN Handled)
{
    PUDF_FILE_INFO parent;
    PUDF_DATALOC_INFO dloc;
    PDIR_INDEX_HDR parentIndex;
    PDIR_INDEX_ITEM entry;
    PUDF_DELETE_PREFREE record = NULL;
    int8 *sector = NULL, *parentBefore = NULL, *fidBefore = NULL;
    uint32 bitmapPhysical = 0, bitmapMetadata = 0;
    uint32 childPart, parentPart, fidLba, childFeLba, parentFeLba;
    uint32 parentFeFlags;
    uint8 oldFlags, oldCharacteristics;
    NTSTATUS status;
    BOOLEAN bitmapHeld = FALSE, attached = FALSE;
    BOOLEAN parentTouched = FALSE, fidTouched = FALSE;
    BOOLEAN uncertain = FALSE, committed = FALSE;
    FILE_ID removedId;

    *Handled = FALSE;
    if (!IrpContext || IrpContext->MajorFunction != IRP_MJ_CLEANUP || Vcb->CDR_Mode ||
        Vcb->SectorSize != 512 || !Vcb->LVid || Vcb->origIntegrityType != INTEGRITY_TYPE_CLOSE ||
        Vcb->VcbCondition != VcbMounted || Vcb->FsDeviceType != FILE_DEVICE_DISK_FILE_SYSTEM ||
        (Vcb->VcbState & (VCB_STATE_VOLUME_READ_ONLY | VCB_STATE_REMOVABLE_MEDIA)) || !FileInfo ||
        !FileInfo->Fcb || FileInfo->Fcb->FcbCleanup || !UDFIsADirectory(FileInfo) ||
        UDFIsAStreamDir(FileInfo) || UDFHasAStreamDir(FileInfo) || !FileInfo->FileIdent ||
        !(dloc = FileInfo->Dloc) || dloc->CommonFcb != FileInfo->Fcb || !dloc->DirIndex ||
        !UDFIsDirEmpty(dloc->DirIndex) || UDFGetFileLinkCount(FileInfo) != 1 ||
        !dloc->DataLoc.Offset || dloc->DataLoc.Length != 40 || !dloc->FELoc.Mapping ||
        dloc->FELoc.Mapping[0].extLength != 512 ||
        (dloc->FELoc.Mapping[1].extLength & UDF_EXTENT_LENGTH_MASK) ||
        (dloc->FE_Flags & UDF_FE_FLAG_FE_MODIFIED) || dloc->DataLoc.Modified ||
        dloc->AllocLoc.Modified || dloc->FELoc.Modified || !(parent = FileInfo->ParentFile) ||
        !parent->Dloc || !parent->Dloc->FileEntry || !parent->Dloc->FELoc.Mapping ||
        parent->Dloc->FELoc.Mapping[0].extLength != 512 ||
        (parent->Dloc->FELoc.Mapping[1].extLength & UDF_EXTENT_LENGTH_MASK) ||
        parent->Dloc->DataLoc.Offset || !parent->Dloc->DataLoc.Mapping ||
        !(parentIndex = parent->Dloc->DirIndex) || FileInfo->Index < 2 ||
        !(entry = UDFDirIndex(parentIndex, FileInfo->Index)) ||
        !(entry->FileCharacteristics & FILE_DIRECTORY) ||
        (entry->FileCharacteristics & FILE_DELETED) ||
        !(FileInfo->FileIdent->fileCharacteristics & FILE_DIRECTORY) ||
        (FileInfo->FileIdent->fileCharacteristics & FILE_DELETED) ||
        UDFDeleteParentHasOtherDirtyFid(parentIndex, FileInfo->Index) ||
        entry->Length != FileInfo->FileIdentLen || !entry->Length || entry->Length > 512 ||
        (entry->Offset & 511) > 512 - entry->Length || parent->Dloc->DataLoc.Length < 0 ||
        (uint64)entry->Offset + entry->Length > (uint64)parent->Dloc->DataLoc.Length ||
        UDFGetFileLinkCount(parent) < 2 || UDFGetFileLinkCount(parent) == UDF_INVALID_LINK_COUNT)
        return STATUS_NOT_SUPPORTED;

    childFeLba = dloc->FELoc.Mapping[0].extLocation;
    parentFeLba = parent->Dloc->FELoc.Mapping[0].extLocation;
    childPart = UDFGetRefPartNumByPhysLba(Vcb, childFeLba);
    parentPart = UDFGetRefPartNumByPhysLba(Vcb, parentFeLba);
    fidLba = UDFExtentOffsetToLba(Vcb,
                                  parent->Dloc->DataLoc.Mapping,
                                  entry->Offset,
                                  NULL,
                                  NULL,
                                  NULL,
                                  NULL);
    if (childPart == (uint32)-1 || parentPart == (uint32)-1 || fidLba == LBA_OUT_OF_EXTENT ||
        !UDFDeleteHasIndependentMetadataMirror(Vcb, childFeLba) ||
        !UDFDeleteHasIndependentMetadataMirror(Vcb, parentFeLba) ||
        !UDFDeleteHasIndependentMetadataMirror(Vcb, fidLba))
        return STATUS_NOT_SUPPORTED;

    status = UDFBuildDeletePrefree(Vcb, FileInfo, &record, &bitmapPhysical, &bitmapMetadata);
    if (status == STATUS_NOT_SUPPORTED)
        return status;
    *Handled = TRUE;
    if (!NT_SUCCESS(status))
        return status;
    if (record->RangeCount != 1 || !record->Ranges[0].Metadata || record->Ranges[0].BitCount != 1)
    {
        MyFreePool__(record);
        *Handled = FALSE;
        return STATUS_NOT_SUPPORTED;
    }
    sector = (int8 *)MyAllocatePool__(NonPagedPool, 512);
    parentBefore = (int8 *)MyAllocatePool__(NonPagedPool, 512);
    fidBefore = (int8 *)MyAllocatePool__(NonPagedPool, FileInfo->FileIdentLen);
    if (!sector || !parentBefore || !fidBefore)
    {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto cleanup;
    }

    status = UDFOpenIntegrityForWrite(IrpContext, Vcb, FALSE);
    if (!NT_SUCCESS(status))
        goto cleanup;
    status = UDFFlushFile__(IrpContext, Vcb, parent, 0);
    if (!NT_SUCCESS(status))
    {
        Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
        goto cleanup;
    }
    status = UDFBarrierFlushDevice(Vcb->TargetDeviceObject);
    if (!NT_SUCCESS(status))
    {
        Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
        goto cleanup;
    }
    /* A prior append or retag may have changed the parent's mapping while
     * preflushing it.  This transaction cannot use a stale FID address. */
    parentIndex = parent->Dloc->DirIndex;
    entry = parentIndex ? UDFDirIndex(parentIndex, FileInfo->Index) : NULL;
    if (parent->Dloc->DataLoc.Modified || parent->Dloc->AllocLoc.Modified ||
        parent->Dloc->FELoc.Modified || (parent->Dloc->FE_Flags & UDF_FE_FLAG_FE_MODIFIED) ||
        parent->Dloc->DataLoc.Offset || !entry || entry->Length != FileInfo->FileIdentLen ||
        (entry->FileCharacteristics & FILE_DELETED) ||
        UDFDeleteParentHasOtherDirtyFid(parentIndex, FileInfo->Index) ||
        fidLba != UDFExtentOffsetToLba(Vcb,
                                       parent->Dloc->DataLoc.Mapping,
                                       entry->Offset,
                                       NULL,
                                       NULL,
                                       NULL,
                                       NULL) ||
        !UDFDeleteHasIndependentMetadataMirror(Vcb, parentFeLba) ||
        !UDFDeleteHasIndependentMetadataMirror(Vcb, fidLba))
    {
        status = STATUS_CANNOT_DELETE;
        goto cleanup;
    }
    parentFeFlags = parent->Dloc->FE_Flags;
    oldFlags = entry->FI_Flags;
    oldCharacteristics = entry->FileCharacteristics;
    RtlCopyMemory(parentBefore, parent->Dloc->FileEntry, 512);
    RtlCopyMemory(fidBefore, FileInfo->FileIdent, FileInfo->FileIdentLen);
    removedId = UDFGetNTFileId(Vcb, FileInfo);
    UDFPrint(("UDFS empty-dir prefree start FE %lx parentFE %lx FID %lx\n",
              (ULONG)childFeLba,
              (ULONG)parentFeLba,
              (ULONG)fidLba));

    _SEH2_TRY
    {
        UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
        bitmapHeld = TRUE;
        status = UDFValidateDeletePrefreeBitmaps(IrpContext,
                                                 Vcb,
                                                 bitmapPhysical,
                                                 bitmapMetadata,
                                                 sector);
        if (NT_SUCCESS(status))
        {
            record->Next = Vcb->DeletePrefreeList;
            Vcb->DeletePrefreeList = record;
            Vcb->DeletePrefreeCount++;
            dloc->DeletePrefree = record;
            attached = TRUE;
            uncertain = TRUE;
            status = UDFWriteDeletePrefreeBitmaps(IrpContext,
                                                  Vcb,
                                                  record,
                                                  bitmapPhysical,
                                                  bitmapMetadata,
                                                  sector,
                                                  &uncertain);
        }
        if (NT_SUCCESS(status))
            status = UDFBarrierFlushDevice(Vcb->TargetDeviceObject);
        UDFReleaseResource(&(Vcb->BitMapResource1));
        bitmapHeld = FALSE;

        if (NT_SUCCESS(status))
        {
            UDFDecFileLinkCount(parent);
            parentTouched = TRUE;
            status = UDFFlushFE(IrpContext, Vcb, parent, parentPart);
        }
        if (NT_SUCCESS(status))
            status = UDFBarrierFlushDevice(Vcb->TargetDeviceObject);
        if (NT_SUCCESS(status))
        {
            entry->FI_Flags |= UDF_FI_FLAG_FI_MODIFIED;
            entry->FileCharacteristics |= FILE_DELETED;
            FileInfo->FileIdent->fileCharacteristics |= FILE_DELETED;
            RtlZeroMemory(&FileInfo->FileIdent->icb, sizeof(long_ad));
            fidTouched = TRUE;
            status = UDFFlushFI(IrpContext, Vcb, FileInfo, childPart);
        }
        if (NT_SUCCESS(status))
            status = UDFBarrierFlushDevice(Vcb->TargetDeviceObject);
        if (NT_SUCCESS(status))
        {
            committed = TRUE;
            parentIndex->DelCount++;
            UDFChangeFileCounter(Vcb, FALSE, FALSE);
            UDFDecFileLinkCount(FileInfo);
            dloc->FE_Flags &= ~UDF_FE_FLAG_FE_MODIFIED;
            dloc->FE_Flags |= UDF_FE_FLAG_FREE_DEFERRED;
            UDFRemoveFileId(Vcb, removedId);
            UDFPrint(("UDFS empty-dir prefree committed FE %lx\n", (ULONG)childFeLba));
            /* Cleanup owns the FCB until teardown. The overlay keeps its
             * freed on-disk FE bit unavailable to RAM allocation meanwhile. */
        }
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination() || !NT_SUCCESS(status))
        {
            if (uncertain || _SEH2_AbnormalTermination())
                Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
            if (!committed && fidTouched)
            {
                RtlCopyMemory(FileInfo->FileIdent, fidBefore, FileInfo->FileIdentLen);
                entry->FileCharacteristics = oldCharacteristics;
                entry->FI_Flags = oldFlags;
            }
            if (!committed && parentTouched)
            {
                RtlCopyMemory(parent->Dloc->FileEntry, parentBefore, 512);
                parent->Dloc->FE_Flags = parentFeFlags;
            }
            if (!committed && attached)
            {
                if (!bitmapHeld)
                {
                    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
                    bitmapHeld = TRUE;
                }
                UDFDetachDeletePrefree(Vcb, dloc);
                record = NULL;
                attached = FALSE;
            }
        }
        if (bitmapHeld)
            UDFReleaseResource(&(Vcb->BitMapResource1));
    }
    _SEH2_END;

cleanup:
    if (fidBefore)
        MyFreePool__(fidBefore);
    if (parentBefore)
        MyFreePool__(parentBefore);
    if (sector)
        MyFreePool__(sector);
    if (record && !attached)
        MyFreePool__(record);
    return status;
}

/*
    This routine marks file as deleted & decrements file link counter.
    It can optionaly free allocation space
 */
/* OpenCount counts references held by children, not user handles of a stream.
 * FcbCleanup is decremented when that stream's last FILE_OBJECT is cleaned up.
 * Check the shared Dloc's FCB because a directory-index FI may be a parallel
 * FI rather than the one attached to the open handle. */
BOOLEAN
UDFStreamDirectoryHasLiveHandles(IN PUDF_FILE_INFO SDirInfo)
{
    PDIR_INDEX_ITEM Entry;
    PUDF_FILE_INFO StreamInfo;
    PFCB StreamFcb;
    uint_di Index;

    if (!SDirInfo || !SDirInfo->Dloc || !SDirInfo->Dloc->DirIndex)
        return FALSE;

    for (Index = 2; (Entry = UDFDirIndex(SDirInfo->Dloc->DirIndex, Index)); Index++)
    {
        StreamInfo = Entry->FileInfo;
        if (!StreamInfo)
            continue;
        StreamFcb = StreamInfo->Dloc ? StreamInfo->Dloc->CommonFcb : NULL;
        if (!StreamFcb)
            StreamFcb = StreamInfo->Fcb;
        if (StreamFcb && StreamFcb->FcbCleanup)
            return TRUE;
    }
    return FALSE;
}

/* Stream deletion owns exactly one successful open reference. A failed
 * flush/unlink must not mark an FCB deleted; a failed close must not free it. */
static NTSTATUS
UDFDeleteSyncStatus(NTSTATUS Status)
{
    return Status == STATUS_PENDING ? STATUS_IO_DEVICE_ERROR : Status;
}

/* Once a tombstone or owner link has changed, subsequent writeback must
 * not treat a failed deletion as a successful metadata generation. */
VOID
UDFLatchDeleteFailure(PVCB Vcb, NTSTATUS Status)
{
    Status = UDFDeleteSyncStatus(Status);
    if (!NT_SUCCESS(Status))
    {
        InterlockedCompareExchange(&Vcb->DeleteFailureStatus, Status, STATUS_SUCCESS);
        Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
    }
}

static NTSTATUS
UDFUnlinkFlushedStream(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_FILE_INFO FileInfo)
{
    NTSTATUS status = UDFDeleteSyncStatus(UDFFlushFile__(IrpContext, Vcb, FileInfo, 0));
    if (NT_SUCCESS(status))
        status = UDFDeleteSyncStatus(UDFUnlinkFile__(IrpContext, Vcb, FileInfo, TRUE));
    if (NT_SUCCESS(status) && FileInfo->Fcb)
    {
        FileInfo->Fcb->FcbState |= UDF_FCB_DELETED;
        FileInfo->Fcb->FcbState &= ~(UDF_FCB_DELETE_ON_CLOSE | UDF_FCB_DELETE_PARENT);
    }
    return status;
}

static NTSTATUS
UDFCloseDeletedStream(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_FILE_INFO FileInfo,
                      NTSTATUS Status)
{
    NTSTATUS closeStatus = UDFDeleteSyncStatus(UDFCloseFile__(IrpContext, Vcb, FileInfo));
    if (NT_SUCCESS(Status))
    {
        Status = closeStatus;
        UDFLatchDeleteFailure(Vcb, Status);
    }
    if (NT_SUCCESS(Status) && (UDFCleanUpFile__(Vcb, FileInfo) & UDF_FREE_FILEINFO))
        MyFreePool__(FileInfo);
    return Status;
}

/* Open may publish a partially initialized FI without granting a reference.
 * Only the cleanup protocol may authorize freeing that FI. */
static VOID
UDFCleanupFailedStreamOpen(PVCB Vcb, PUDF_FILE_INFO FileInfo)
{
    if (FileInfo && (UDFCleanUpFile__(Vcb, FileInfo) & UDF_FREE_FILEINFO))
        MyFreePool__(FileInfo);
}

static NTSTATUS
UDFAcquireDeleteStreamDirectory(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_FILE_INFO FileInfo)
{
    PUDF_DATALOC_INFO dloc = FileInfo->Dloc;
    PUDF_FILE_INFO stream;
    NTSTATUS status;

    if (dloc->SDirInfo)
    {
        UDFReferenceFile__(dloc->SDirInfo);
        return STATUS_SUCCESS;
    }
    status = UDFDeleteSyncStatus(UDFOpenStreamDir__(IrpContext, Vcb, FileInfo, &dloc->SDirInfo));
    if (!NT_SUCCESS(status))
    {
        stream = dloc->SDirInfo;
        if (stream)
        {
            if (UDFCleanUpFile__(Vcb, stream) & UDF_FREE_FILEINFO)
            {
                dloc->SDirInfo = NULL;
                MyFreePool__(stream);
            }
            else
                UDFLatchDeleteFailure(Vcb, status);
        }
    }
    return status;
}

/* The stream directory's owner FE contains the reference being removed.
 * Publish that FE as well as the deleted stream before reusing allocation. */
static NTSTATUS
UDFPublishDeleteMetadata(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_FILE_INFO FileInfo,
                         BOOLEAN IsSDir)
{
    NTSTATUS status = UDFDeleteSyncStatus(UDFFlushFile__(IrpContext, Vcb, FileInfo, 0));
    if (NT_SUCCESS(status) && IsSDir)
        status = UDFDeleteSyncStatus(UDFFlushFile__(IrpContext, Vcb, FileInfo->ParentFile, 0));
    if (NT_SUCCESS(status) && !Vcb->CDR_Mode &&
        Vcb->VcbCondition == VcbMounted && Vcb->FsDeviceType == FILE_DEVICE_DISK_FILE_SYSTEM &&
        !(Vcb->VcbState & VCB_STATE_REMOVABLE_MEDIA))
        status = UDFDeleteSyncStatus(UDFBarrierFlushDevice(Vcb->TargetDeviceObject));
    UDFLatchDeleteFailure(Vcb, status);
    return status;
}

NTSTATUS
UDFUnlinkFile__(IN PIRP_CONTEXT IrpContext,
                IN PVCB Vcb,
                IN PUDF_FILE_INFO FileInfo,
                IN BOOLEAN FreeSpace)
{
    uint_di Index; // index of file to be deleted
    uint16 lc;
    PUDF_DATALOC_INFO Dloc;
    PUDF_FILE_INFO DirInfo;
    PUDF_FILE_INFO SDirInfo;
    PDIR_INDEX_HDR hDirNdx;
    PDIR_INDEX_HDR hCurDirNdx;
    PDIR_INDEX_ITEM DirNdx;
    NTSTATUS status;
    BOOLEAN IsSDir;
    BOOLEAN FinalFileLink;
    uint8 OldCharacteristics = 0;
    uint8 OldFidCharacteristics = 0;
    uint8 OldFiFlags = 0;
    uint32 OldFeFlags = 0;
    long_ad OldIcb;
    FILE_ID RemovedFileId;
    BOOLEAN RemoveFileId;
    BOOLEAN CommitBarrierFailed = FALSE;
    BOOLEAN PrefreeModified = FALSE;
    BOOLEAN PrefreeLockHeld = FALSE;
    BOOLEAN PrefreeAttached = FALSE;
    BOOLEAN DirectoryHandled = FALSE;
    PUDF_DELETE_PREFREE Prefree = NULL;
    int8 *PrefreeSector = NULL;
    uint32 PhysicalBitmapLba = 0, MetadataBitmapLba = 0;
    NTSTATUS RestoreStatus;

    AdPrint(("UDFUnlinkFile__:\n"));
    if (!FileInfo)
        return STATUS_SUCCESS;

    status = UDFVolumeWriteFailureStatus(Vcb);
    if (!NT_SUCCESS(status))
        return status;
    ValidateFileInfo(FileInfo);
    RemoveFileId = FileInfo->Fcb != NULL;
    if (RemoveFileId)
        RemovedFileId = UDFGetNTFileId(Vcb, FileInfo);

    // check references
    Dloc = FileInfo->Dloc;
    // Original check was too strict: (OpenCount) || (RefCount > 1)
    // Problem: When we open a file via UDFOpenFile__ to delete it during rename,
    // that adds +1 to RefCount. If there's also a delayed-close reference,
    // RefCount becomes 2 and unlink fails even though OpenCount=0.
    // Fix: Only check OpenCount. RefCount will be properly managed by Close/CleanUp.
    // The key insight is: OpenCount tracks actual user handles, RefCount tracks
    // internal references. If no user has the file open (OpenCount=0), we should
    // be able to unlink it.
    // When FreeSpace=FALSE (rename/move), we only unlink the FID from the
    // directory — the file data stays intact. OpenCount/RefCount/SDirInfo checks
    // are not relevant because the file remains alive under a new name.
    if (FreeSpace)
    {
        if (UDFIsAStreamDir(FileInfo) || UDFHasAStreamDir(FileInfo) || UDFIsADirectory(FileInfo))
        {
            // Skip OpenCount/RefCount checks for:
            // - SDir: delayed-close streams may hold OpenCount > 0.
            // - File with SDir: SDir + stream LCBs contribute to counts.
            // - Directory: delayed-close children (already unlinked) may
            //   hold OpenCount > 0 via FCB reference chain. Directory
            //   emptiness is verified by UDFIsDirEmpty below.
        }
        else
        {
            if (FileInfo->OpenCount)
            {
                AdPrint(("UDFUnlinkFile__: OpenCount=%d, cannot delete\n", FileInfo->OpenCount));
                return STATUS_CANNOT_DELETE;
            }
            if (FileInfo->RefCount > 2)
            {
                AdPrint(("UDFUnlinkFile__: RefCount=%d > 2, cannot delete\n", FileInfo->RefCount));
                return STATUS_CANNOT_DELETE;
            }
        }
    }
    ASSERT(FileInfo->RefCount >= 1);
    DirInfo = FileInfo->ParentFile;
    // root dir or self
    if (!DirInfo || ((FileInfo->Index < 2) && !UDFIsAStreamDir(FileInfo)))
        return STATUS_CANNOT_DELETE;
    hDirNdx = DirInfo->Dloc->DirIndex;
    Index = FileInfo->Index;
    // we can't delete modified file
    // it should be closed & reopened (or flushed) before deletion
    DirNdx = UDFDirIndex(hDirNdx, Index);
#if defined UDF_DBG
    if (DirNdx && DirNdx->FName.Buffer)
    {
        AdPrint(("Unlink: %wZ\n", &DirNdx->FName));
    }
#endif // UDF_DBG
    if (FreeSpace && ((Dloc->FE_Flags & UDF_FE_FLAG_FE_MODIFIED) || Dloc->DataLoc.Modified ||
                      Dloc->AllocLoc.Modified || Dloc->FELoc.Modified ||
                      (DirNdx && (DirNdx->FI_Flags & UDF_FI_FLAG_FI_MODIFIED))))
    {
        return STATUS_CANNOT_DELETE;
    }
    /* A live named-stream handle must retain the stream directory and its
     * owner until cleanup.  This check precedes every FID/link-count change;
     * returning STATUS_CANNOT_DELETE later would leave a dirty parent FID. */
    if (FreeSpace &&
        UDFStreamDirectoryHasLiveHandles(UDFIsAStreamDir(FileInfo) ? FileInfo
                                                                  : (UDFHasAStreamDir(FileInfo)
                                                                         ? Dloc->SDirInfo
                                                                         : NULL)))
        return STATUS_CANNOT_DELETE;
    IsSDir = UDFIsAStreamDir(FileInfo);
    if (!IsSDir && (!DirNdx || !FileInfo->FileIdent))
        return STATUS_FILE_CORRUPT_ERROR;
    if (FreeSpace && UDFIsADirectory(FileInfo))
    {
        status = UDFTryPreparedEmptyDirectoryUnlink(IrpContext, Vcb, FileInfo, &DirectoryHandled);
        if (DirectoryHandled)
            return status;
    }
    /* An ordinary final-link delete may fail while writing its FID. Save the
     * state that must be restored before cleanup can flush the parent. */
    if (FreeSpace && UDFGetFileLinkCount(FileInfo) == 1 && !UDFIsADirectory(FileInfo) &&
        !UDFIsAStream(FileInfo) && !UDFHasAStreamDir(FileInfo) && FileInfo->FileIdent)
    {
        OldCharacteristics = DirNdx->FileCharacteristics;
        OldFidCharacteristics = FileInfo->FileIdent->fileCharacteristics;
        OldFiFlags = DirNdx->FI_Flags;
        OldFeFlags = Dloc->FE_Flags;
        RtlCopyMemory(&OldIcb, &FileInfo->FileIdent->icb, sizeof(OldIcb));
    }
    SDirInfo = Dloc->SDirInfo;
    /* Delete child streams before changing the owner's link or ICB. */
    if (FreeSpace && IsSDir && UDFGetFileLinkCount(FileInfo) <= 1)
    {
        status = UDFUnlinkAllFilesInDir(IrpContext, Vcb, FileInfo);
        if (!NT_SUCCESS(status))
            return status;
    }
    /*    if (FreeSpace && SDirInfo) {
        UDFPrint(("Unlink: SDirInfo should be NULL !!!\n"));
        BrutePoint();
        return STATUS_CANNOT_DELETE;
    }*/
    // stream directory can be deleted even being not empty
    // otherwise we should perform some checks
    if (!IsSDir)
    {
        // check if not empty direcory
        if ((DirNdx->FileCharacteristics & FILE_DIRECTORY) && (hCurDirNdx = Dloc->DirIndex) &&
            FreeSpace)
        {
            if (!UDFIsDirEmpty(hCurDirNdx))
                return STATUS_DIRECTORY_NOT_EMPTY;
        }
        DirNdx->FI_Flags |= UDF_FI_FLAG_FI_MODIFIED;
        DirNdx->FileCharacteristics |= FILE_DELETED;
        FileInfo->FileIdent->fileCharacteristics |= FILE_DELETED;
        hDirNdx->DelCount++;
        if (!UDFIsAStream(FileInfo))
            UDFChangeFileCounter(Vcb, !UDFIsADirectory(FileInfo), FALSE);
        else if (FreeSpace)
            UDFAddToStreamOwnerSize(FileInfo, -UDFGetFileSize(FileInfo));
        if (UDFIsADirectory(FileInfo) && FileInfo->ParentFile)
        {

            // FID of subdir parent counts as a link to the parent
            UDFDecFileLinkCount(FileInfo->ParentFile);
        }
    }
    else
    { // FID of stream dir parent link to owning file
        if (FileInfo->ParentFile)
        {

            UDFDecFileLinkCount(FileInfo->ParentFile);
        }
    }
    lc = UDFGetFileLinkCount(FileInfo);
    FinalFileLink = (lc == 1);

    if (lc)
    {

        UDFDecFileLinkCount(FileInfo);
        lc--;
    }

    if (!IsSDir && (lc == 1) && UDFHasAStreamDir(FileInfo) && !UDFIsSDirDeleted(Dloc->SDirInfo))
    {
        lc = 0;
    }

    if (DirNdx)
    {
        if (FreeSpace)
        {
            DirNdx->FI_Flags |= UDF_FI_FLAG_FI_MODIFIED;
            DirNdx->FI_Flags &= ~UDF_FI_FLAG_SYS_ATTR;
        }
        // Root Files (Root/SDir/Vat/etc.) has no FileIdent...
        if (FileInfo->FileIdent)
            RtlZeroMemory(&(FileInfo->FileIdent->icb), sizeof(long_ad));
    }
    // caller wishes to free allocation, but we can't do it due to
    // alive links. In this case we should just remove reference
    if (FreeSpace && lc)
    {
        ((icbtag *)(Dloc->FileEntry + 1))->parentICBLocation.logicalBlockNum = 0;
        ((icbtag *)(Dloc->FileEntry + 1))->parentICBLocation.partitionReferenceNum = 0;
        Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
    }
    else
        // if caller wishes to free file allocation &
        // there are no more references(links) to this file, lets do it >;->
        if (FreeSpace && !lc)
        {
            if (UDFHasAStreamDir(FileInfo) && !UDFIsSDirDeleted(Dloc->SDirInfo))
            {
                // We have a stream directory associated with the final link.
                status = UDFAcquireDeleteStreamDirectory(IrpContext, Vcb, FileInfo);
                if (!NT_SUCCESS(status))
                {
                    UDFLatchDeleteFailure(Vcb, status);
                    return status;
                }
                SDirInfo = Dloc->SDirInfo;
                status = UDFUnlinkFlushedStream(IrpContext, Vcb, SDirInfo);
                UDFLatchDeleteFailure(Vcb, status);
                status = UDFCloseDeletedStream(IrpContext, Vcb, SDirInfo, status);
                if (!NT_SUCCESS(status))
                {
                    /* The base FID was already changed. Do not publish it or
                     * release its storage after an incomplete stream delete. */
                    UDFLatchDeleteFailure(Vcb, status);
                    return status;
                }
                // update FileInfo
                ASSERT(Dloc->FileEntry);
                RtlZeroMemory(&(((PEXTENDED_FILE_ENTRY)(Dloc->FileEntry))->streamDirectoryICB),
                              sizeof(long_ad));
                FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
            }
            else if (IsSDir)
            {
                // update parent FileInfo
                ASSERT(FileInfo->ParentFile->Dloc->FileEntry);
                RtlZeroMemory(&(((PEXTENDED_FILE_ENTRY)(FileInfo->ParentFile->Dloc->FileEntry))
                                    ->streamDirectoryICB),
                              sizeof(long_ad));
                FileInfo->ParentFile->Dloc->FE_Flags &= ~UDF_FE_FLAG_HAS_SDIR;
                FileInfo->ParentFile->Dloc->FE_Flags |=
                    (UDF_FE_FLAG_FE_MODIFIED | UDF_FE_FLAG_HAS_DEL_SDIR);
                FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_IS_DEL_SDIR;
            }
            // The last name of an ordinary file is being removed. Commit its
            // deleted FID before freeing any blocks; the now unreachable FE need
            // not be rewritten solely to record a zero link count. Its dirty
            // allocation state was rejected above, and open FCBs still defer the
            // physical free until they leave FcbTable.
            // Keep stream, directory, sequential-media and unmount paths intact.
            uint32 PartNum;
            if (FinalFileLink && !UDFIsADirectory(FileInfo) && !UDFIsAStream(FileInfo) &&
                !UDFHasAStreamDir(FileInfo) && FileInfo->FileIdent && !Vcb->CDR_Mode &&
                Vcb->VcbCondition == VcbMounted &&
                Vcb->FsDeviceType == FILE_DEVICE_DISK_FILE_SYSTEM &&
                !(Vcb->VcbState & VCB_STATE_REMOVABLE_MEDIA) &&
                ((PartNum = UDFGetRefPartNumByPhysLba(Vcb, Dloc->FELoc.Mapping[0].extLocation)) !=
                 (uint32)-1))
            {
                /* A supported final-link delete pre-frees its exact on-disk
             * bitmap bits while RAM still reserves them, barriers that
             * generation, then barriers the FID tombstone.  Both crash
             * sides are repairable by the existing complete owner graph. */
                if (UDFExtentOffsetToLba(Vcb,
                                         DirInfo->Dloc->DataLoc.Mapping,
                                         DirNdx->Offset,
                                         NULL,
                                         NULL,
                                         NULL,
                                         NULL) != LBA_OUT_OF_EXTENT)
                    status = UDFBuildDeletePrefree(Vcb,
                                                   FileInfo,
                                                   &Prefree,
                                                   &PhysicalBitmapLba,
                                                   &MetadataBitmapLba);
                else
                    status = STATUS_NOT_SUPPORTED;
                if (NT_SUCCESS(status))
                {
                    _SEH2_TRY
                    {
                        PrefreeSector = (int8 *)MyAllocatePool__(NonPagedPool, 512);
                        if (!PrefreeSector)
                            status = STATUS_INSUFFICIENT_RESOURCES;
                        if (NT_SUCCESS(status))
                            status = UDFOpenIntegrityForWrite(IrpContext, Vcb, FALSE);
                        if (NT_SUCCESS(status))
                        {
                            UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
                            PrefreeLockHeld = TRUE;
                            status = UDFValidateDeletePrefreeBitmaps(IrpContext,
                                                                     Vcb,
                                                                     PhysicalBitmapLba,
                                                                     MetadataBitmapLba,
                                                                     PrefreeSector);
                            if (NT_SUCCESS(status))
                            {
                                Prefree->Next = Vcb->DeletePrefreeList;
                                Vcb->DeletePrefreeList = Prefree;
                                Vcb->DeletePrefreeCount++;
                                Dloc->DeletePrefree = Prefree;
                                PrefreeAttached = TRUE;
                                status = UDFWriteDeletePrefreeBitmaps(IrpContext,
                                                                      Vcb,
                                                                      Prefree,
                                                                      PhysicalBitmapLba,
                                                                      MetadataBitmapLba,
                                                                      PrefreeSector,
                                                                      &PrefreeModified);
                                if (NT_SUCCESS(status))
                                    status = UDFDeleteSyncStatus(UDFBarrierFlushDevice(Vcb->TargetDeviceObject));
                                if (NT_SUCCESS(status))
                                {
                                    uint32 rangeIndex;
                                    /* The dense bitmap's old copy tracks the
                                 * actual disk generation.  Without this,
                                 * free then reallocate can leave RAM equal
                                 * to the old copy, so the next volume flush
                                 * skips writing the now-used disk bit. */
                                    for (rangeIndex = 0; rangeIndex < Prefree->RangeCount;
                                         ++rangeIndex)
                                    {
                                        PUDF_DELETE_PREFREE_RANGE range =
                                            &Prefree->Ranges[rangeIndex];
                                        if (!range->Metadata)
                                            UDFSetFreeBits(Vcb->FSBM_OldBitmap,
                                                           range->FirstBit,
                                                           range->BitCount);
                                    }
                                }
                                if (NT_SUCCESS(status))
                                    status = UDFDeleteSyncStatus(UDFFlushFI(IrpContext, Vcb, FileInfo, PartNum));
                                if (NT_SUCCESS(status))
                                    status = UDFDeleteSyncStatus(UDFBarrierFlushDevice(Vcb->TargetDeviceObject));
                                if (!NT_SUCCESS(status))
                                {
                                    /* Any failed write or barrier leaves an
                                 * uncertain durable generation. */
                                    CommitBarrierFailed = TRUE;
                                    UDFLatchDeleteFailure(Vcb, status);
                                    UDFDetachDeletePrefree(Vcb, Dloc);
                                    Prefree = NULL;
                                    PrefreeAttached = FALSE;
                                }
                            }
                        }
                    }
                    _SEH2_FINALLY
                    {
                        if (_SEH2_AbnormalTermination())
                        {
                            UDFLatchDeleteFailure(Vcb, STATUS_IO_DEVICE_ERROR);
                            if (PrefreeAttached)
                            {
                                UDFDetachDeletePrefree(Vcb, Dloc);
                                Prefree = NULL;
                            }
                        }
                        if (PrefreeLockHeld)
                            UDFReleaseResource(&(Vcb->BitMapResource1));
                        if (PrefreeSector)
                            MyFreePool__(PrefreeSector);
                        if (Prefree && (!NT_SUCCESS(status) || _SEH2_AbnormalTermination()))
                            MyFreePool__(Prefree);
                    }
                    _SEH2_END;
                    if (NT_SUCCESS(status))
                        UDFPrint(("UDFS unlink prefree: FE %x, ranges %u\n",
                                  Dloc->FELoc.Mapping[0].extLocation,
                                  Dloc->DeletePrefree->RangeCount));
                }
                else if (status == STATUS_NOT_SUPPORTED)
                {
                    /* Preserve ordinary deletion on layouts not yet covered by
                 * the bounded prefree protocol.  R250 still orders any
                 * subsequent reuse behind the tombstone. */
                    status = UDFDeleteSyncStatus(UDFFlushFI(IrpContext, Vcb, FileInfo, PartNum));
                    if (NT_SUCCESS(status))
                    {
                        status = UDFDeleteSyncStatus(UDFBarrierFlushDevice(Vcb->TargetDeviceObject));
                        if (!NT_SUCCESS(status))
                        {
                            CommitBarrierFailed = TRUE;
                            UDFLatchDeleteFailure(Vcb, status);
                        }
                    }
                }
                if (!NT_SUCCESS(status))
                {
                    /* The FID was changed in memory before UDFFlushFI. A later
                 * parent flush must not turn this failed unlink into a delete.
                 * Keep the FE and its allocation reachable, and retry writing
                 * the original FID in case the failed write was partial. */
                    DirNdx->FileCharacteristics = OldCharacteristics;
                    FileInfo->FileIdent->fileCharacteristics = OldFidCharacteristics;
                    RtlCopyMemory(&FileInfo->FileIdent->icb, &OldIcb, sizeof(OldIcb));
                    DirNdx->FI_Flags = OldFiFlags | UDF_FI_FLAG_FI_MODIFIED;
                    hDirNdx->DelCount--;
                    UDFChangeFileCounter(Vcb, TRUE, TRUE);
                    UDFIncFileLinkCount(FileInfo);
                    Dloc->FE_Flags = OldFeFlags;
                    if (!CommitBarrierFailed)
                    {
                        RestoreStatus = UDFDeleteSyncStatus(UDFFlushFI(IrpContext, Vcb, FileInfo, PartNum));
                        if (NT_SUCCESS(RestoreStatus))
                            RestoreStatus = UDFDeleteSyncStatus(UDFBarrierFlushDevice(Vcb->TargetDeviceObject));
                        if (NT_SUCCESS(RestoreStatus))
                            DirNdx->FI_Flags = OldFiFlags;
                        else
                            UDFLatchDeleteFailure(Vcb, RestoreStatus);
                    }
                    return status;
                }
                Dloc->FE_Flags &= ~UDF_FE_FLAG_FE_MODIFIED;
            }
            else
            {
                status = UDFPublishDeleteMetadata(IrpContext, Vcb, FileInfo, IsSDir);
                if (!NT_SUCCESS(status))
                    return status;
            }

            status = UDFVolumeWriteFailureStatus(Vcb);
            if (!NT_SUCCESS(status))
                return status;
            if ((Dloc->FE_Flags & UDF_FE_FLAG_FREE_DEFERRED) || Dloc->CommonFcb)
            {

                // Defer block freeing while an FCB still owns this Dloc.
                // Dloc->CommonFcb != NULL means this LBA is still keyed in
                // Vcb->FcbTable. Freeing the FE block now would let a freshly
                // created file reuse the LBA while the stale FCB lingers (the
                // cleanup->close window, or delayed close), so the reused FCB
                // accumulates parent LCBs from several incarnations and trips the
                // multi-parent ASSERT(!Recursive) in UDFTeardownStructures.
                // Keep the block allocated and the Dloc in cache; UDFCleanUpFile__
                // performs the actual free at the last Dloc reference (KeepDloc=FALSE),
                // which is exactly when the owning FCB is torn down (CommonFcb cleared).
                Dloc->FE_Flags |= UDF_FE_FLAG_FREE_DEFERRED;
            }
            else
            {

                // Remove the Dloc lookup before its FE bit becomes allocatable.
                // The overlay is independent of the lookup and stays present
                // until RAM release finishes under the bitmap lock.
                if (Dloc->CacheIndex)
                {
                    status = UDFUnlinkDloc(Vcb, Dloc);
                    if (!NT_SUCCESS(status))
                    {
                        UDFCowFail(Vcb, status);
                        return status;
                    }
                }
                if (Dloc->DeletePrefree)
                    UDFReleasePrefreedAllocation(Vcb, DirInfo, FileInfo);
                else
                    UDFFreeFileAllocation(Vcb, DirInfo, FileInfo);
                ASSERT(!(FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_FE_MODIFIED));
                FileInfo->Dloc->FE_Flags &= ~UDF_FE_FLAG_FE_MODIFIED;
            }
        }

    /* A refused or failed unlink leaves the namespace entry reachable.
     * Drop its by-ID path cache only after the namespace change succeeds. */
    if (RemoveFileId)
        UDFRemoveFileId(Vcb, RemovedFileId);
    return STATUS_SUCCESS;
} // end UDFUnlinkFile__()

/*
    Drop the stream directory (and all named streams) of a file that itself stays
    alive — used on overwrite/supersede. Unlike the full-delete path (where the base
    file is torn down synchronously with its SDir), here the base survives, so we must
    explicitly detach the in-memory base<->SDir prefix LCB; otherwise a later teardown
    of the open base would follow a link to a freed SDir (use-after-free).

    Retire only the open reference acquired here. Unreferenced FileInfo can
    be freed by the cleanup protocol; delayed-close owners keep their deleted
    SDir attached until normal teardown. Remove unused prefix LCBs and
    balance the parent references without draining unrelated stream references.

    Requires exclusive Vcb access.
*/
NTSTATUS
UDFDeleteAllStreams(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo)
{
    NTSTATUS status;
    PUDF_FILE_INFO SDirInfo;
    PUDF_DATALOC_INFO Dloc;
    PFCB SDirFcb;

    ValidateFileInfo(FileInfo);
    Dloc = FileInfo->Dloc;

    if (!UDFHasAStreamDir(FileInfo) || UDFIsSDirDeleted(Dloc->SDirInfo))
    {
        return STATUS_SUCCESS;
    }

    status = UDFVolumeWriteFailureStatus(Vcb);
    if (!NT_SUCCESS(status))
        return status;
    status = UDFAcquireDeleteStreamDirectory(IrpContext, Vcb, FileInfo);
    if (!NT_SUCCESS(status))
        return status;
    SDirInfo = Dloc->SDirInfo;

    // Delete the streams and the stream directory on disk. UDFUnlinkFile__ on an
    // SDir runs the deltree of its streams and clears the base file's HAS_SDIR /
    // streamDirectoryICB (its IsSDir branch). Data blocks are freed there (or
    // deferred while an FCB still owns the Dloc).
    status = UDFUnlinkFlushedStream(IrpContext, Vcb, SDirInfo);
    if (!NT_SUCCESS(status))
        return UDFCloseDeletedStream(IrpContext, Vcb, SDirInfo, status);

    // Detach the in-memory base<->SDir prefix LCB(s). The base file survives the
    // overwrite, so this link must go now — otherwise teardown of the base would
    // later follow it to a freed SDir. Balance the base references exactly as
    // UDFTeardownStructures does when it removes a prefix.
    SDirFcb = SDirInfo->Fcb;
    if (SDirFcb)
    {

        UDFLockVcb(IrpContext, Vcb);
        _SEH2_TRY
        {
            while (!IsListEmpty(&SDirFcb->ParentLcbQueue))
            {
                PLCB Lcb = CONTAINING_RECORD(SDirFcb->ParentLcbQueue.Flink,
                                              struct LCB, ChildFcbLinks);
                PFCB ParentFcb = Lcb->ParentFcb;
                if (Lcb->Reference != 0)
                    break;
                UDFRemovePrefix(IrpContext, Lcb);
                if (ParentFcb)
                {
                    /* The prefix is gone, so its FCB hold must be balanced
                     * even if closing the parent FI reports an I/O error. */
                    _SEH2_TRY
                    {
                        if (ParentFcb->FileInfo)
                            status = UDFDeleteSyncStatus(UDFCloseFile__(IrpContext, Vcb,
                                                                        ParentFcb->FileInfo));
                    }
                    _SEH2_FINALLY
                    {
                        InterlockedDecrement((PLONG)&ParentFcb->FcbReference);
                    }
                    _SEH2_END;
                    if (!NT_SUCCESS(status))
                        break;
                }
            }
        }
        _SEH2_FINALLY
        {
            if (_SEH2_AbnormalTermination())
                UDFLatchDeleteFailure(Vcb, STATUS_IO_DEVICE_ERROR);
            UDFUnlockVcb(IrpContext, Vcb);
        }
        _SEH2_END;
    }

    /* Retire only our reference. Other FI/FCB owners keep the deleted
     * directory attached until their normal cleanup runs. */
    UDFLatchDeleteFailure(Vcb, status);
    status = UDFCloseDeletedStream(IrpContext, Vcb, SDirInfo, status);
    if (!NT_SUCCESS(status))
        return status;
    Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;

    status = UDFDeleteSyncStatus(UDFFlushFile__(IrpContext, Vcb, FileInfo, 0));
    UDFLatchDeleteFailure(Vcb, status);
    return status;
} // end UDFDeleteAllStreams()

NTSTATUS
UDFUnlinkAllFilesInDir(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN PUDF_FILE_INFO DirInfo)
{
    PDIR_INDEX_HDR hCurDirNdx;
    PDIR_INDEX_ITEM CurDirNdx;
    PUDF_FILE_INFO FileInfo;
    NTSTATUS status;
    uint_di i;

    hCurDirNdx = DirInfo->Dloc->DirIndex;
    // Retain the stream directory while a child still has a live handle.
    // Callers normally preflight before changing their own FID as well.
    if (UDFStreamDirectoryHasLiveHandles(DirInfo))
        return STATUS_CANNOT_DELETE;
    // start deletion
    for (i = 2; (CurDirNdx = UDFDirIndex(hCurDirNdx, i)); i++)
    {

        FileInfo = NULL;

        status = UDFDeleteSyncStatus(UDFOpenFile__(IrpContext, Vcb, FALSE, TRUE, NULL,
                                                  DirInfo, &FileInfo, &i));
        if (!NT_SUCCESS(status))
        {
            UDFCleanupFailedStreamOpen(Vcb, FileInfo);
            if (status == STATUS_FILE_DELETED)
                continue;
            return status;
        }

        status = UDFUnlinkFlushedStream(IrpContext, Vcb, FileInfo);
        status = UDFCloseDeletedStream(IrpContext, Vcb, FileInfo, status);
        if (!NT_SUCCESS(status))
            return status;
    }
    return STATUS_SUCCESS;
} // end UDFUnlinkAllFilesInDir()

/* Namespace resources protect the incoming raw FI and parent. Serialize
 * reference admission and parallel-owner publication with DLOC retirement.
 * No filesystem I/O is performed while holding DlocResource. */
static NTSTATUS
UDFOpenCachedFileInfo(PVCB Vcb, PUDF_FILE_INFO Parent, uint_di Index,
                      PUDF_FILE_INFO Source, PDIR_INDEX_ITEM DirNdx,
                      PUDF_FILE_INFO *Result)
{
    PUDF_FILE_INFO FileInfo = Source;
    PUDF_FILE_INFO Parallel;
    NTSTATUS status = STATUS_SUCCESS;

    *Result = NULL;
    UDFAcquireResourceExclusive(&Vcb->DlocResource, TRUE);
    _SEH2_TRY
    {
        if (!Source->Dloc || !Parent->Dloc || !Source->NextLinkedFile ||
            !Source->PrevLinkedFile ||
            Source->NextLinkedFile->PrevLinkedFile != Source ||
            Source->PrevLinkedFile->NextLinkedFile != Source ||
            Source->NextLinkedFile->Dloc != Source->Dloc ||
            Source->PrevLinkedFile->Dloc != Source->Dloc)
            try_return(status = STATUS_FILE_CORRUPT_ERROR);
        if ((Source->Dloc->FE_Flags | Parent->Dloc->FE_Flags) & UDF_FE_FLAG_RETIRING)
            try_return(status = STATUS_SHARING_PAUSED);

        if (Source->ParentFile != Parent && (!DirNdx || Source->Index >= 2))
        {
            Parallel = UDFLocateParallelFI(Parent, Index, Source);
            if (Parallel->ParentFile == Parent && Parallel->Index == Index)
            {
                if (Parallel->Dloc != Source->Dloc)
                    try_return(status = STATUS_FILE_CORRUPT_ERROR);
                FileInfo = Parallel;
            }
            else
            {
                FileInfo = (PUDF_FILE_INFO)MyAllocatePoolTag__(UDF_FILE_INFO_MT,
                              sizeof(UDF_FILE_INFO), DirNdx ? MEM_FINF_TAG : MEM_SDFINF_TAG);
                if (!FileInfo)
                    try_return(status = STATUS_INSUFFICIENT_RESOURCES);
                /* Only the on-disk identity is shared. A parallel FI starts
                 * without open children, references, FCB or list ownership. */
                RtlZeroMemory(FileInfo, sizeof(UDF_FILE_INFO));
                FileInfo->Dloc = Source->Dloc;
                FileInfo->FileIdent = Source->FileIdent;
                FileInfo->FileIdentLen = Source->FileIdentLen;
                FileInfo->Index = Index;
                FileInfo->ParentFile = Parent;
                UDFInsertLinkedFile(FileInfo, Source);
                if (DirNdx)
                    DirNdx->FI_Flags |= UDF_FI_FLAG_LINKED;
            }
        }
        UDFReferenceFile__(FileInfo);
        *Result = FileInfo;
    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        UDFReleaseResource(&Vcb->DlocResource);
    }
    _SEH2_END;
    return status;
}

/*
    This routine inits UDF_FILE_INFO structure for specified file
    If it returns status != STATUS_SUCCESS caller should call UDFCleanUpFile__
    for returned pointer *WITHOUT* using UDFCloseFile__
 */
NTSTATUS
UDFOpenFile__(IN PIRP_CONTEXT IrpContext,
              IN PVCB Vcb,
              IN BOOLEAN IgnoreCase,
              IN BOOLEAN NotDeleted,
              IN PUNICODE_STRING fn,
              IN PUDF_FILE_INFO DirInfo,
              OUT PUDF_FILE_INFO *_FileInfo, // this is to be filled & doesn't contain
                                             // any pointers
              IN uint_di *IndexToOpen)
{
    NTSTATUS status;
    uint_di i = 0;
    EXTENT_AD FEExt;
    uint16 Ident;
    PDIR_INDEX_HDR hDirNdx;
    PDIR_INDEX_ITEM DirNdx;
    PUDF_FILE_INFO FileInfo;
    *_FileInfo = NULL;
    if (DirInfo->Dloc->FE_Flags & UDF_FE_FLAG_RETIRING)
        return STATUS_SHARING_PAUSED;
    hDirNdx = DirInfo->Dloc->DirIndex;
    if (!hDirNdx)
        return STATUS_NOT_A_DIRECTORY;

    // find specified file in directory index
    // if it is already known, skip this foolish code
    if (IndexToOpen)
    {
        i = *IndexToOpen;
    }
    else if (!NT_SUCCESS(status = UDFFindFile(Vcb, IgnoreCase, NotDeleted, fn, DirInfo, &i)))
        return status;
    // do this check for OpenByIndex
    // some routines may send invalid Index
    if (!(DirNdx = UDFDirIndex(hDirNdx, i)))
        return STATUS_OBJECT_NAME_NOT_FOUND;
    if ((FileInfo = DirNdx->FileInfo))
    {
        // file is already opened.
        if (FileInfo->Dloc && (FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_RETIRING))
            return STATUS_SHARING_PAUSED;
        if ((DirNdx->FileCharacteristics & FILE_DELETED) && NotDeleted)
        {
            AdPrint(("  FILE_DELETED on open\n"));
            return STATUS_FILE_DELETED;
        }
        return UDFOpenCachedFileInfo(Vcb, DirInfo, i, FileInfo, DirNdx, _FileInfo);
    }
    else if (IndexToOpen)
    {
        if ((DirNdx->FileCharacteristics & FILE_DELETED) && NotDeleted)
        {
            AdPrint(("  FILE_DELETED on open (2)\n"));
            return STATUS_FILE_DELETED;
        }
    }
    FileInfo =
        (PUDF_FILE_INFO)MyAllocatePoolTag__(UDF_FILE_INFO_MT, sizeof(UDF_FILE_INFO), MEM_FINF_TAG);
    *_FileInfo = FileInfo;
    if (!FileInfo)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(FileInfo, sizeof(UDF_FILE_INFO));
    // init horizontal links
    FileInfo->NextLinkedFile = FileInfo->PrevLinkedFile = FileInfo;
    // read FileIdent
    FileInfo->FileIdent =
        (PFILE_IDENT_DESC)MyAllocatePoolTag__(NonPagedPool, DirNdx->Length, MEM_FID_TAG);
    if (!(FileInfo->FileIdent))
        return STATUS_INSUFFICIENT_RESOURCES;
    FileInfo->FileIdentLen = DirNdx->Length;
    if (!NT_SUCCESS(status = UDFReadFile__(IrpContext,
                                           Vcb,
                                           DirInfo,
                                           DirNdx->Offset,
                                           DirNdx->Length,
                                           FALSE,
                                           (int8 *)(FileInfo->FileIdent))))
        return status;
    if (FileInfo->FileIdent->descTag.tagIdent != TID_FILE_IDENT_DESC)
    {
        BrutePoint();
        return STATUS_FILE_CORRUPT_ERROR;
    }
    // check for opened links
    if (!NT_SUCCESS(
            status = UDFStoreDloc(Vcb,
                                  FileInfo,
                                  UDFPartLbaToPhys(Vcb, &(FileInfo->FileIdent->icb.extLocation)))))
        return status;
    // init pointer to parent object
    FileInfo->Index = i;
    FileInfo->ParentFile = DirInfo;
    // UDFStoreDloc has already linked a shared cache owner.
    if (FileInfo->Dloc->FileEntry)
    {
        // Dloc cached in UDFOpenFile__ — skip FE read from disk
        goto init_tree_entry;
    }
    // read (Ex)FileEntry
    FileInfo->Dloc->FileEntry =
        (tag *)MyAllocatePoolTag__(NonPagedPool, Vcb->SectorSize, MEM_FE_TAG);
    if (!(FileInfo->Dloc->FileEntry))
        return STATUS_INSUFFICIENT_RESOURCES;
    status = UDFReadFileEntry(IrpContext,
                              Vcb,
                              &FileInfo->FileIdent->icb,
                              (PFILE_ENTRY)(FileInfo->Dloc->FileEntry),
                              &Ident);

    if (!NT_SUCCESS(status))
    {
        return status;
    }

    // build mappings for Data & AllocDescs
    if (!FileInfo->Dloc->AllocLoc.Mapping)
    {
        FEExt.extLength = FileInfo->FileIdent->icb.extLength;
        FEExt.extLocation = UDFPartLbaToPhys(Vcb, &(FileInfo->FileIdent->icb.extLocation));
        if (FEExt.extLocation == LBA_OUT_OF_EXTENT)
        {
            return STATUS_FILE_CORRUPT_ERROR;
        }
        FileInfo->Dloc->AllocLoc.Mapping = UDFExtentToMapping(&FEExt);
        if (!(FileInfo->Dloc->AllocLoc.Mapping))
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    // read location info
    status = UDFLoadExtInfo(IrpContext,
                            Vcb,
                            (PFILE_ENTRY)(FileInfo->Dloc->FileEntry),
                            &FileInfo->FileIdent->icb,
                            &FileInfo->Dloc->DataLoc,
                            &FileInfo->Dloc->AllocLoc);
    if (!NT_SUCCESS(status))
        return status;
    // init (Ex)FileEntry mapping
    FileInfo->Dloc->FELoc.Length = (FileInfo->Dloc->DataLoc.Offset)
                                       ? FileInfo->Dloc->DataLoc.Offset
                                       : FileInfo->Dloc->AllocLoc.Offset;
    //    FileInfo->Dloc->FELoc.Offset = 0;
    FileInfo->Dloc->FELoc.Mapping = UDFExtentToMapping(&FEExt);
    FileInfo->Dloc->FileEntryLen = (uint32)(FileInfo->Dloc->FELoc.Length);
    // we get here immediately when opened link encountered
init_tree_entry:
    // init back pointer from parent object
    ASSERT(!DirNdx->FileInfo);
    DirNdx->FileInfo = FileInfo;
    // init DirIndex
    if (UDFGetFileLinkCount(FileInfo) > 1)
    {
        DirNdx->FI_Flags |= UDF_FI_FLAG_LINKED;
    }
    else
    {
        DirNdx->FI_Flags &= ~UDF_FI_FLAG_LINKED;
    }
    // Keep FE buffer at SectorSize — FlushFE may write full sector for in-ICB mode
    // check if this file has a SDir
    if ((FileInfo->Dloc->FileEntry->tagIdent == TID_EXTENDED_FILE_ENTRY) &&
        ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))->streamDirectoryICB.extLength)
        FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_HAS_SDIR;
    if (!(FileInfo->FileIdent->fileCharacteristics & FILE_DIRECTORY))
    {
        UDFReferenceFile__(FileInfo);
        ASSERT(FileInfo->ParentFile == DirInfo);
        UDFReleaseDloc(Vcb, FileInfo->Dloc);
        return STATUS_SUCCESS;
    }

    UDFCheckSpaceAllocation(Vcb, 0, FileInfo->Dloc->DataLoc.Mapping, AS_USED); // check if used

    // build index for directories
    if (!FileInfo->Dloc->DirIndex)
    {
        status = UDFIndexDirectory(IrpContext, Vcb, FileInfo);
        if (!NT_SUCCESS(status))
            return status;
    }
    UDFReferenceFile__(FileInfo);
    UDFReleaseDloc(Vcb, FileInfo->Dloc);
    ASSERT(FileInfo->ParentFile == DirInfo);

    return status;
} // end UDFOpenFile__()

/*
    Open file from directory context.
    This is called after UDFFindDirEntry to open the found file.
 */
NTSTATUS
UDFOpenFileInfoFromDirContext(IN PIRP_CONTEXT IrpContext,
                              IN PVCB Vcb,
                              IN PDIR_ENUM_CONTEXT DirContext,
                              IN BOOLEAN NotDeleted,
                              OUT PUDF_FILE_INFO *_FileInfo)
{
    NTSTATUS status;
    EXTENT_AD FEExt;
    uint16 Ident;
    PDIR_INDEX_ITEM DirNdx = DirContext->DirNdx;
    PUDF_FILE_INFO DirInfo = DirContext->ParentInfo;
    PUDF_FILE_INFO FileInfo;
    uint_di i = DirContext->Index;

    *_FileInfo = NULL;
    if (!DirNdx)
    {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    if (DirInfo->Dloc->FE_Flags & UDF_FE_FLAG_RETIRING)
        return STATUS_SHARING_PAUSED;

    if ((FileInfo = DirNdx->FileInfo))
    {
        // file is already opened
        if (FileInfo->Dloc && (FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_RETIRING))
            return STATUS_SHARING_PAUSED;
        if ((DirNdx->FileCharacteristics & FILE_DELETED) && NotDeleted)
        {
            AdPrint(("  FILE_DELETED on open\n"));
            return STATUS_FILE_DELETED;
        }
        return UDFOpenCachedFileInfo(Vcb, DirInfo, i, FileInfo, DirNdx, _FileInfo);
    }

    // Check deleted for new open
    if ((DirNdx->FileCharacteristics & FILE_DELETED) && NotDeleted)
    {
        AdPrint(("  FILE_DELETED on open (2)\n"));
        return STATUS_FILE_DELETED;
    }

    FileInfo =
        (PUDF_FILE_INFO)MyAllocatePoolTag__(UDF_FILE_INFO_MT, sizeof(UDF_FILE_INFO), MEM_FINF_TAG);
    *_FileInfo = FileInfo;
    if (!FileInfo)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(FileInfo, sizeof(UDF_FILE_INFO));
    // init horizontal links
    FileInfo->NextLinkedFile = FileInfo->PrevLinkedFile = FileInfo;
    // read FileIdent
    FileInfo->FileIdent =
        (PFILE_IDENT_DESC)MyAllocatePoolTag__(NonPagedPool, DirNdx->Length, MEM_FID_TAG);
    if (!(FileInfo->FileIdent))
        return STATUS_INSUFFICIENT_RESOURCES;
    FileInfo->FileIdentLen = DirNdx->Length;
    if (!NT_SUCCESS(status = UDFReadFile__(IrpContext,
                                           Vcb,
                                           DirInfo,
                                           DirNdx->Offset,
                                           DirNdx->Length,
                                           FALSE,
                                           (int8 *)(FileInfo->FileIdent))))
        return status;
    if (FileInfo->FileIdent->descTag.tagIdent != TID_FILE_IDENT_DESC)
    {
        BrutePoint();
        return STATUS_FILE_CORRUPT_ERROR;
    }
    // check for opened links
    if (!NT_SUCCESS(
            status = UDFStoreDloc(Vcb,
                                  FileInfo,
                                  UDFPartLbaToPhys(Vcb, &(FileInfo->FileIdent->icb.extLocation)))))
        return status;
    // init pointer to parent object
    FileInfo->Index = i;
    FileInfo->ParentFile = DirInfo;
    // UDFStoreDloc has already linked a shared cache owner.
    if (FileInfo->Dloc->FileEntry)
        goto init_tree_entry;
    // read (Ex)FileEntry
    FileInfo->Dloc->FileEntry =
        (tag *)MyAllocatePoolTag__(NonPagedPool, Vcb->SectorSize, MEM_FE_TAG);
    if (!(FileInfo->Dloc->FileEntry))
        return STATUS_INSUFFICIENT_RESOURCES;
    status = UDFReadFileEntry(IrpContext,
                              Vcb,
                              &FileInfo->FileIdent->icb,
                              (PFILE_ENTRY)(FileInfo->Dloc->FileEntry),
                              &Ident);
    if (!NT_SUCCESS(status))
    {
        return status;
    }
    // build mappings for Data & AllocDescs
    if (!FileInfo->Dloc->AllocLoc.Mapping)
    {
        FEExt.extLength = FileInfo->FileIdent->icb.extLength;
        FEExt.extLocation = UDFPartLbaToPhys(Vcb, &(FileInfo->FileIdent->icb.extLocation));
        if (FEExt.extLocation == LBA_OUT_OF_EXTENT)
            return STATUS_FILE_CORRUPT_ERROR;
        FileInfo->Dloc->AllocLoc.Mapping = UDFExtentToMapping(&FEExt);
        if (!(FileInfo->Dloc->AllocLoc.Mapping))
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    // read location info
    status = UDFLoadExtInfo(IrpContext,
                            Vcb,
                            (PFILE_ENTRY)(FileInfo->Dloc->FileEntry),
                            &FileInfo->FileIdent->icb,
                            &FileInfo->Dloc->DataLoc,
                            &FileInfo->Dloc->AllocLoc);
    if (!NT_SUCCESS(status))
        return status;
    // init (Ex)FileEntry mapping
    FileInfo->Dloc->FELoc.Length = (FileInfo->Dloc->DataLoc.Offset)
                                       ? FileInfo->Dloc->DataLoc.Offset
                                       : FileInfo->Dloc->AllocLoc.Offset;
    FileInfo->Dloc->FELoc.Mapping = UDFExtentToMapping(&FEExt);
    FileInfo->Dloc->FileEntryLen = (uint32)(FileInfo->Dloc->FELoc.Length);
    // we get here immediately when opened link encountered
init_tree_entry:
    // init back pointer from parent object
    ASSERT(!DirNdx->FileInfo);
    DirNdx->FileInfo = FileInfo;
    // init DirIndex
    if (UDFGetFileLinkCount(FileInfo) > 1)
    {
        DirNdx->FI_Flags |= UDF_FI_FLAG_LINKED;
    }
    else
    {
        DirNdx->FI_Flags &= ~UDF_FI_FLAG_LINKED;
    }
    // Keep FE buffer at SectorSize — FlushFE may write full sector for in-ICB mode
    // check if this file has a SDir
    if ((FileInfo->Dloc->FileEntry->tagIdent == TID_EXTENDED_FILE_ENTRY) &&
        ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))->streamDirectoryICB.extLength)
        FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_HAS_SDIR;
    if (!(FileInfo->FileIdent->fileCharacteristics & FILE_DIRECTORY))
    {
        UDFReferenceFile__(FileInfo);
        ASSERT(FileInfo->ParentFile == DirInfo);
        UDFReleaseDloc(Vcb, FileInfo->Dloc);
        return STATUS_SUCCESS;
    }

    UDFCheckSpaceAllocation(Vcb, 0, FileInfo->Dloc->DataLoc.Mapping, AS_USED);

    // build index for directories
    if (!FileInfo->Dloc->DirIndex)
    {
        status = UDFIndexDirectory(IrpContext, Vcb, FileInfo);
        if (!NT_SUCCESS(status))
        {
            return status;
        }
    }
    UDFReferenceFile__(FileInfo);
    UDFReleaseDloc(Vcb, FileInfo->Dloc);
    ASSERT(FileInfo->ParentFile == DirInfo);

    return status;
} // end UDFOpenFileInfoFromDirContext()

/*
    This routine inits UDF_FILE_INFO structure for root directory
 */
NTSTATUS
UDFOpenRootFile__(IN PIRP_CONTEXT IrpContext,
                  IN PVCB Vcb,
                  IN lb_addr *RootLoc,
                  OUT PUDF_FILE_INFO FileInfo)
{
    uint32 RootLBA;
    NTSTATUS status;
    //    uint32 PartNum = RootLoc->partitionReferenceNum;
    uint32 LBS = Vcb->SectorSize;
    uint16 Ident;
    LONG_AD FELoc;
    EXTENT_AD FEExt;
    uint8 FileType;

    RtlZeroMemory(FileInfo, sizeof(UDF_FILE_INFO));
    RootLBA = UDFPartLbaToPhys(Vcb, RootLoc);
    if (RootLBA == LBA_OUT_OF_EXTENT)
        return STATUS_FILE_CORRUPT_ERROR;
    FELoc.extLocation = *RootLoc;
    FELoc.extLength = LBS;
    // init horizontal links
    FileInfo->NextLinkedFile = FileInfo->PrevLinkedFile = FileInfo;
    // check for opened links
    if (!NT_SUCCESS(status = UDFStoreDloc(Vcb, FileInfo, RootLBA)))
        return status;
    if (FileInfo->Dloc->FileEntry)
        goto init_tree_entry;
    // read (Ex)FileEntry
    FileInfo->Dloc->FileEntry = (tag *)MyAllocatePoolTag__(NonPagedPool, LBS, MEM_FE_TAG);
    if (!(FileInfo->Dloc->FileEntry))
        return STATUS_INSUFFICIENT_RESOURCES;

    if (!NT_SUCCESS(status = UDFReadFileEntry(IrpContext,
                                              Vcb,
                                              &FELoc,
                                              (PFILE_ENTRY)(FileInfo->Dloc->FileEntry),
                                              &Ident)))
        return status;
    // build mappings for Data & AllocDescs
    FEExt.extLength = LBS;
    FEExt.extLocation = UDFPartLbaToPhys(Vcb, &(FELoc.extLocation));
    if (FEExt.extLocation == LBA_OUT_OF_EXTENT)
        return STATUS_FILE_CORRUPT_ERROR;
    FileInfo->Dloc->FELoc.Mapping = UDFExtentToMapping(&FEExt);
    if (!(FileInfo->Dloc->FELoc.Mapping))
        return STATUS_INSUFFICIENT_RESOURCES;
    // build mappings for AllocDescs
    if (!FileInfo->Dloc->AllocLoc.Mapping)
    {
        FileInfo->Dloc->AllocLoc.Mapping = UDFExtentToMapping(&FEExt);
        if (!(FileInfo->Dloc->AllocLoc.Mapping))
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!NT_SUCCESS(status = UDFLoadExtInfo(IrpContext,
                                            Vcb,
                                            (PFILE_ENTRY)(FileInfo->Dloc->FileEntry),
                                            &FELoc,
                                            &FileInfo->Dloc->DataLoc,
                                            &FileInfo->Dloc->AllocLoc)))
        return status;
    FileInfo->Dloc->FileEntryLen =
        (uint32)(FileInfo->Dloc->FELoc.Length = (FileInfo->Dloc->DataLoc.Offset)
                                                    ? FileInfo->Dloc->DataLoc.Offset
                                                    : FileInfo->Dloc->AllocLoc.Offset);
init_tree_entry:
    // Keep FE buffer at SectorSize — FlushFE may write full sector for in-ICB mode
    // init DirIndex
    if ((FileType = ((icbtag *)((FileInfo->Dloc->FileEntry) + 1))->fileType) !=
            UDF_FILE_TYPE_DIRECTORY &&
        (FileType != UDF_FILE_TYPE_STREAMDIR))
    {
        UDFReferenceFile__(FileInfo);
        UDFReleaseDloc(Vcb, FileInfo->Dloc);
        return STATUS_SUCCESS;
    }
    // build index for directories
    if (!FileInfo->Dloc->DirIndex)
    {
        status = UDFIndexDirectory(IrpContext, Vcb, FileInfo);
        if (!NT_SUCCESS(status))
            return status;
    }
    UDFReferenceFile__(FileInfo);
    UDFReleaseDloc(Vcb, FileInfo->Dloc);

    return status;
} // end UDFOpenRootFile__()

/*
    This routine frees all memory blocks referenced by given FileInfo
 */
// Directory index ownership alone is not proof that a child is dead.
// Do not clear references, detach an FCB, or discard dirty data to force
// recursive cleanup. Retain the parent as the retry owner on refusal.
/* A stream directory has its own lifetime. Predict the cleanup refusal
 * before the owning FCB loses its namespace and table identity. */
BOOLEAN
UDFCanRetireStreamOwner(PUDF_FILE_INFO FileInfo, PFCB DetachingFcb)
{
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;
    if (!Dloc || !Dloc->SDirInfo)
        return TRUE;
    if (!FileInfo->NextLinkedFile)
        return FALSE;
    if (!Dloc->LinkRefCount &&
        (!Dloc->CommonFcb || Dloc->CommonFcb == DetachingFcb) &&
        FileInfo->NextLinkedFile == FileInfo)
        return FALSE;
    if (Dloc->SDirInfo->ParentFile == FileInfo && !UDFLocateAnyParallelFI(FileInfo))
        return FALSE;
    return TRUE;
}

/* A shared DLOC survives removal of this FI. Serialize the pointer-only
 * unlink with cached admission; never hold DlocResource across recursive
 * cleanup, metadata I/O or physical allocation release. */
static ULONG
UDFDetachSharedFileInfo(PVCB Vcb, PUDF_FILE_INFO FileInfo, PBOOLEAN Handled)
{
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;
    PUDF_FILE_INFO Parallel;
    PDIR_INDEX_ITEM Entry, ChildEntry;
    PFILE_IDENT_DESC RetiredIdent = NULL;
    BOOLEAN IdentShared = FALSE, AnchorPresent;
    ULONG result = UDF_FREE_NOTHING;

    *Handled = TRUE;
    UDFAcquireResourceExclusive(&Vcb->DlocResource, TRUE);
    _SEH2_TRY
    {
        if (!Dloc || FileInfo->Dloc != Dloc || FileInfo->RefCount || FileInfo->OpenCount ||
            FileInfo->Fcb || !Dloc->LinkedFileInfo || Dloc->LinkedFileInfo->Dloc != Dloc ||
            (Dloc->FE_Flags & UDF_FE_FLAG_RETIRING) ||
            !FileInfo->NextLinkedFile || !FileInfo->PrevLinkedFile ||
            FileInfo->NextLinkedFile->PrevLinkedFile != FileInfo ||
            FileInfo->PrevLinkedFile->NextLinkedFile != FileInfo ||
            FileInfo->NextLinkedFile->Dloc != Dloc || FileInfo->PrevLinkedFile->Dloc != Dloc)
            try_return(result);

        if (FileInfo->NextLinkedFile == FileInfo)
        {
            /* A live FCB or aggregate reference may still depend on this
             * sole FI. Otherwise the caller can attempt last-owner teardown. */
            if (Dloc->LinkedFileInfo == FileInfo && !Dloc->CommonFcb && !Dloc->LinkRefCount)
                *Handled = FALSE;
            try_return(result);
        }

        AnchorPresent = Dloc->LinkedFileInfo == FileInfo;
        for (PUDF_FILE_INFO Cursor = FileInfo->NextLinkedFile; Cursor != FileInfo;
             Cursor = Cursor->NextLinkedFile)
        {
            if (!Cursor || Cursor->Dloc != Dloc || !Cursor->NextLinkedFile ||
                Cursor->NextLinkedFile->PrevLinkedFile != Cursor)
                try_return(result);
            if (Cursor->FileIdent == FileInfo->FileIdent)
                IdentShared = TRUE;
            if (Dloc->LinkedFileInfo == Cursor)
                AnchorPresent = TRUE;
        }
        if (!AnchorPresent || !UDFCanRetireFileOwner(Vcb, FileInfo, NULL) ||
            !UDFCanRetireStreamOwner(FileInfo, NULL))
            try_return(result);

        Parallel = UDFLocateAnyParallelFI(FileInfo);
        if (Dloc->DirIndex)
        {
            for (uint_di i = 2; (Entry = UDFDirIndex(Dloc->DirIndex, i)); ++i)
            {
                if (Entry->FileInfo && Entry->FileInfo->Dloc)
                {
                    ChildEntry = UDFDirIndex(Entry->FileInfo->Dloc->DirIndex, 1);
                    if (ChildEntry && ChildEntry->FileInfo == FileInfo)
                        ChildEntry->FileInfo = Parallel ? Parallel : FileInfo->PrevLinkedFile;
                }
            }
        }
        if (Dloc->SDirInfo)
        {
            if (Dloc->SDirInfo->ParentFile == FileInfo)
                Dloc->SDirInfo->ParentFile = Parallel;
            if (!UDFIsSDirDeleted(Dloc->SDirInfo) && Dloc->SDirInfo->Dloc)
            {
                Entry = UDFDirIndex(Dloc->SDirInfo->Dloc->DirIndex, 1);
                if (Entry && Entry->FileInfo == FileInfo)
                    Entry->FileInfo = Parallel;
            }
        }
        if (FileInfo->ParentFile)
        {
            PUDF_DATALOC_INFO ParentDloc = FileInfo->ParentFile->Dloc;
            if (ParentDloc->SDirInfo == FileInfo)
                ParentDloc->SDirInfo = FileInfo->PrevLinkedFile;
            Entry = UDFDirIndex(ParentDloc->DirIndex, FileInfo->Index);
            if (Entry && Entry->FileInfo == FileInfo)
                Entry->FileInfo = Parallel;
        }
        Entry = UDFDirIndex(Dloc->DirIndex, 0);
        if (Entry && Entry->FileInfo == FileInfo)
            Entry->FileInfo = FileInfo->PrevLinkedFile;

        FileInfo->NextLinkedFile->PrevLinkedFile = FileInfo->PrevLinkedFile;
        FileInfo->PrevLinkedFile->NextLinkedFile = FileInfo->NextLinkedFile;
        if (Dloc->LinkedFileInfo == FileInfo)
            Dloc->LinkedFileInfo = FileInfo->PrevLinkedFile;
        FileInfo->NextLinkedFile = FileInfo->PrevLinkedFile = FileInfo;
        FileInfo->Dloc = NULL;
        if (!IdentShared)
            RetiredIdent = FileInfo->FileIdent;
        FileInfo->FileIdent = NULL;
        FileInfo->ParentFile = NULL;
        if (FileInfo->ListPtr && FileInfo->ListPtr->FileInfo == FileInfo)
            FileInfo->ListPtr->FileInfo = NULL;
        result = UDF_FREE_FILEINFO;
    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        UDFReleaseResource(&Vcb->DlocResource);
    }
    _SEH2_END;
    if (RetiredIdent)
        MyFreePool__(RetiredIdent);
    return result;
}

static BOOLEAN
UDFCanRetireOrphan(PUDF_FILE_INFO Parent, PDIR_INDEX_ITEM Entry)
{
    PUDF_FILE_INFO Child = Entry->FileInfo;
    PUDF_DATALOC_INFO Dloc = Child->Dloc;
    return Dloc && Child->ParentFile == Parent &&
           Child->NextLinkedFile == Child && Child->PrevLinkedFile == Child &&
           !Child->Fcb && !Dloc->CommonFcb && !Child->RefCount &&
           !Child->OpenCount && !Dloc->LinkRefCount &&
           !(Entry->FI_Flags & UDF_FI_FLAG_FI_MODIFIED) &&
           !(Dloc->FE_Flags & (UDF_FE_FLAG_FE_MODIFIED | UDF_FE_FLAG_CACHED_DATA_PENDING |
                                UDF_FE_FLAG_RETIRING)) &&
           !Dloc->DataLoc.Modified && !(Dloc->DataLoc.Flags & EXTENT_FLAG_PREALLOCATED) &&
           !Dloc->AllocLoc.Modified && !Dloc->FELoc.Modified;
}

uint32
UDFCleanUpFile__(IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo)
{
    PUDF_DATALOC_INFO Dloc;
    uint32 lc = 0;
    BOOLEAN IsASDir;
    PDIR_INDEX_ITEM DirNdx = NULL;
#ifdef UDF_DBG
    BOOLEAN Modified = FALSE;
    PDIR_INDEX_HDR hDirNdx;
    uint_di Index;
    PUDF_FILE_INFO DirInfo;
#endif // UDF_DBG

    if (!FileInfo)
        return UDF_FREE_FILEINFO;

    ValidateFileInfo(FileInfo);

    if (FileInfo->OpenCount || FileInfo->RefCount)
    {
        UDFPrint(("UDF: not all references are closed\n"));
        UDFPrint(("     Skipping cleanup\n"));
        UDFPrint(("UDF: OpenCount = %x, RefCount = %x, LinkRefCount = %x\n",
                  FileInfo->OpenCount,
                  FileInfo->RefCount,
                  FileInfo->Dloc ? FileInfo->Dloc->LinkRefCount : 0));
        return UDF_FREE_NOTHING;
    }
    if (FileInfo->Fcb)
    {
        UDFPrint(("Operating System still has references to this file\n"));
        UDFPrint(("     Skipping cleanup\n"));
        //        BrutePoint();
        return UDF_FREE_NOTHING;
    }

    /* A failed append flush still owns its entire generation. Keep the FI
     * reachable from the parent scan for explicit retry instead of freeing
     * its mapping or discarding its buffer during last-close teardown. */
    if (UDFDirectoryAppendPending(FileInfo) ||
        (FileInfo->Dloc && (FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_CACHED_DATA_PENDING)))
        return UDF_FREE_NOTHING;

    /* A failed delete may leave durable metadata pointing at these blocks.
     * Refuse cleanup before changing any parent/child pointers. */
    if (FileInfo->Dloc && (FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_FREE_DEFERRED) &&
        (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
        return UDF_FREE_NOTHING;

    if (!UDFCanRetireFileOwner(Vcb, FileInfo, NULL))
        return UDF_FREE_NOTHING;

    IsASDir = UDFIsAStreamDir(FileInfo);

    if ((Dloc = FileInfo->Dloc))
    {
        BOOLEAN Handled;
        ULONG result = UDFDetachSharedFileInfo(Vcb, FileInfo, &Handled);
        if (Handled)
            return result;

#ifdef UDF_DBG
        DirInfo = FileInfo->ParentFile;
        if (DirInfo)
        {
            hDirNdx = DirInfo->Dloc->DirIndex;
            Index = FileInfo->Index;
            // we can't delete modified file
            // it should be closed & reopened (or flushed) before deletion
            DirNdx = UDFDirIndex(hDirNdx, Index);
            UDFPrint(("Cleanup Mod: %s%s%s%s%s%s\n",
                      (Dloc->FE_Flags & UDF_FE_FLAG_FE_MODIFIED) ? "FE " : "",
                      (Dloc->DataLoc.Modified) ? "DataLoc " : "",
                      (Dloc->DataLoc.Flags & EXTENT_FLAG_PREALLOCATED) ? "Data-PreAlloc " : "",
                      (Dloc->AllocLoc.Modified) ? "AllocLoc " : "",
                      (Dloc->FELoc.Modified) ? "FELoc " : "",
                      (DirNdx && (DirNdx->FI_Flags & UDF_FI_FLAG_FI_MODIFIED)) ? "FI " : ""));
            Modified =
                ((Dloc->FE_Flags & UDF_FE_FLAG_FE_MODIFIED) || Dloc->DataLoc.Modified ||
                 (Dloc->DataLoc.Flags & EXTENT_FLAG_PREALLOCATED) || Dloc->AllocLoc.Modified ||
                 Dloc->FELoc.Modified || (DirNdx && (DirNdx->FI_Flags & UDF_FI_FLAG_FI_MODIFIED)));
        }
#endif // UDF_DBG

        if (!UDFCanRetireStreamOwner(FileInfo, NULL))
            return UDF_FREE_NOTHING;

        if (Dloc->DirIndex)
        {
            for (uint_di i = 2; (DirNdx = UDFDirIndex(Dloc->DirIndex, i)); i++)
            {
                if (DirNdx->FileInfo)
                {
                    // Recursively retire an exclusively owned orphan.
                    PUDF_FILE_INFO OrphanFi = DirNdx->FileInfo;
                    if (!UDFCanRetireOrphan(FileInfo, DirNdx))
                        return UDF_FREE_NOTHING;
                    ULONG cleanupResult = UDFCleanUpFile__(Vcb, OrphanFi);
                    if (!(cleanupResult & UDF_FREE_FILEINFO))
                        return UDF_FREE_NOTHING;
                    ASSERT(OrphanFi->Dloc == NULL);
                    MyFreePool__(OrphanFi);
                    DirNdx->FileInfo = NULL;
                    continue;
                }
            }
        }

        {
            NTSTATUS RetireStatus;
            if (!UDFBeginDlocRetirement(Vcb, FileInfo))
                return UDF_FREE_NOTHING;

            // Execute deferred block freeing — blocks were kept allocated
            // during cleanup to prevent reuse while FCB was in the table.
            // Safe to free now: this is the last Dloc reference.
            if (Dloc->FE_Flags & UDF_FE_FLAG_FREE_DEFERRED)
            {
                if (Dloc->CacheIndex)
                {
                    RetireStatus = UDFUnlinkDloc(Vcb, Dloc);
                    if (!NT_SUCCESS(RetireStatus))
                    {
                        Vcb->FcbDetachFailed = TRUE;
                        UDFCowFail(Vcb, RetireStatus);
                        return UDF_FREE_NOTHING;
                    }
                }
                if (Dloc->DeletePrefree)
                    UDFReleasePrefreedAllocation(Vcb, NULL, FileInfo);
                else
                    UDFFreeFileAllocation(Vcb, NULL, FileInfo);
                Dloc->FE_Flags &= ~(UDF_FE_FLAG_FREE_DEFERRED | UDF_FE_FLAG_FE_MODIFIED);
            }

#ifdef UDF_DBG
            ASSERT(!Modified);
            ASSERT(!(Dloc->FE_Flags & UDF_FE_FLAG_FE_MODIFIED));
            ASSERT(!Dloc->DataLoc.Modified);
            ASSERT(!(Dloc->DataLoc.Flags & EXTENT_FLAG_PREALLOCATED));
            ASSERT(!Dloc->AllocLoc.Modified);
            ASSERT(!Dloc->FELoc.Modified);
            ASSERT(!(DirNdx && (DirNdx->FI_Flags & UDF_FI_FLAG_FI_MODIFIED)));
#endif

#ifndef UDF_TRACK_ONDISK_ALLOCATION
            if (Dloc->DataLoc.Mapping)
                MyFreePool__(Dloc->DataLoc.Mapping);
            if (Dloc->AllocLoc.Mapping)
                MyFreePool__(Dloc->AllocLoc.Mapping);
            if (Dloc->FELoc.Mapping)
                MyFreePool__(Dloc->FELoc.Mapping);
            if (Dloc->FileEntry)
            {
                // plain file
                lc = UDFGetFileLinkCount(FileInfo);
                MyFreePool__(Dloc->FileEntry);
                Dloc->FileEntry = NULL;
            }
            else if (FileInfo->Index >= 2)
            {
                // error durring open operation
                lc = UDF_INVALID_LINK_COUNT;
            }
#endif //UDF_TRACK_ONDISK_ALLOCATION
            if (FileInfo->Dloc->DirIndex)
            {
                uint_di i;
                for (i = 2; (DirNdx = UDFDirIndex(Dloc->DirIndex, i)); i++)
                {
                    ASSERT(!DirNdx->FileInfo);
                    if (DirNdx->FName.Buffer)
                        MyFreePool__(DirNdx->FName.Buffer);
                }
                UDFDirIndexFree(Dloc->DirIndex);
                Dloc->DirIndex = NULL;
#ifdef UDF_TRACK_ONDISK_ALLOCATION
                UDFIndexDirectory(Vcb, FileInfo);
                if (FileInfo->Dloc->DirIndex)
                {
                    for (i = 2; DirNdx = UDFDirIndex(Dloc->DirIndex, i); i++)
                    {
                        ASSERT(!DirNdx->FileInfo);
                        if (DirNdx->FName.Buffer)
                            MyFreePool__(DirNdx->FName.Buffer);
                    }
                    UDFDirIndexFree(Dloc->DirIndex);
                    Dloc->DirIndex = NULL;
                }
#endif //UDF_TRACK_ONDISK_ALLOCATION
            }

#ifdef UDF_TRACK_ONDISK_ALLOCATION
            if (Dloc->AllocLoc.Mapping)
                MyFreePool__(Dloc->AllocLoc.Mapping);
            if (Dloc->FELoc.Mapping)
                MyFreePool__(Dloc->FELoc.Mapping);
            if (Dloc->FileEntry)
            {
                // plain file
                lc = UDFGetFileLinkCount(FileInfo);
                MyFreePool__(Dloc->FileEntry);
                Dloc->FileEntry = NULL;
            }
            else if (FileInfo->Index >= 2)
            {
                // error durring open operation
                lc = UDF_INVALID_LINK_COUNT;
            }
            if (Dloc->DataLoc.Mapping)
            {
                if (lc && (lc != UDF_INVALID_LINK_COUNT))
                {
                    UDFCheckSpaceAllocation(Vcb,
                                            0,
                                            Dloc->DataLoc.Mapping,
                                            AS_USED); // check if used
                }
                else
                {
                    UDFCheckSpaceAllocation(Vcb,
                                            0,
                                            Dloc->DataLoc.Mapping,
                                            AS_FREE); // check if free
                }
                MyFreePool__(Dloc->DataLoc.Mapping);
            }
#endif //UDF_TRACK_ONDISK_ALLOCATION

            if (lc && (lc != UDF_INVALID_LINK_COUNT))
                RetireStatus = UDFRemoveDloc(Vcb, Dloc);
            else
                RetireStatus = UDFFreeDloc(Vcb, Dloc);
            if (!NT_SUCCESS(RetireStatus))
            {
                // Destructive cleanup has begun. Keep the retiring owner,
                // never republish it or repeat cleanup of freed mappings.
                Vcb->FcbDetachFailed = TRUE;
                UDFCowFail(Vcb, RetireStatus);
                return UDF_FREE_NOTHING;
            }
        }
        FileInfo->Dloc = NULL;
    }

    // Cleanup pointers in ParentObject (if any)
    if (IsASDir)
    {
        if (FileInfo->ParentFile->Dloc->SDirInfo == FileInfo)
        {
            FileInfo->ParentFile->Dloc->SDirInfo = NULL;
            FileInfo->ParentFile->Dloc->FE_Flags &= ~UDF_FE_FLAG_HAS_DEL_SDIR;
        }
    }
    else if (FileInfo->ParentFile)
    {
        ASSERT(FileInfo->ParentFile->Dloc);
        DirNdx = UDFDirIndex(FileInfo->ParentFile->Dloc->DirIndex, FileInfo->Index);
        ASSERT(DirNdx);
        if (DirNdx && DirNdx->FileInfo == FileInfo)
            DirNdx->FileInfo = NULL;
    }

    if (FileInfo->FileIdent)
        MyFreePool__(FileInfo->FileIdent);
    FileInfo->FileIdent = NULL;
    // Kill reference to parent object
    FileInfo->ParentFile = NULL;
    // Kill references to parallel object(s) since it has no reference to
    // this one now
    FileInfo->NextLinkedFile = FileInfo->PrevLinkedFile = FileInfo;
    if (FileInfo->ListPtr && FileInfo->ListPtr->FileInfo == FileInfo)
        FileInfo->ListPtr->FileInfo = NULL;
    return UDF_FREE_FILEINFO | UDF_FREE_DLOC;
} // end UDFCleanUpFile__()

/* Predict immediate cleanup refusals before dropping a prefix or table
 * owner. The caller serializes the FI graph; no I/O, allocation or resource
 * acquisition here. Inspect descendants before dropping identity; actual
 * cleanup still requires the existing namespace serialization. */
BOOLEAN
UDFCanRetireFileOwner(PVCB Vcb, PUDF_FILE_INFO FileInfo, PFCB DetachingFcb)
{
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;
    PDIR_INDEX_ITEM Entry;
    uint_di Index;

    if (FileInfo->ParentFile && !FileInfo->ParentFile->Dloc)
        return FALSE;
    if (!Dloc)
        return TRUE; // a partial open may not yet have a Dloc
    if (Dloc->FE_Flags & UDF_FE_FLAG_RETIRING)
        return FALSE;
    if (UDFIsAStreamDir(FileInfo) && !FileInfo->ParentFile)
        return FALSE;
    if (!FileInfo->NextLinkedFile || !FileInfo->PrevLinkedFile ||
        FileInfo->NextLinkedFile->PrevLinkedFile != FileInfo ||
        FileInfo->PrevLinkedFile->NextLinkedFile != FileInfo ||
        FileInfo->NextLinkedFile->Dloc != Dloc || FileInfo->PrevLinkedFile->Dloc != Dloc)
        return FALSE;

    BOOLEAN KeepDloc = Dloc->LinkRefCount ||
                       (Dloc->CommonFcb && Dloc->CommonFcb != DetachingFcb) ||
                       FileInfo->NextLinkedFile != FileInfo;
    if (KeepDloc && FileInfo->NextLinkedFile == FileInfo)
        return FALSE; // No surviving FI can own this Dloc.
    // Walk exclusively owned descendants without allocating or recursing
    // while the VCB mutex is held. Parent/index pairs are the return cursor.
    // Bound the depth of the later recursive engine cleanup as well.
    PUDF_FILE_INFO Cursor = FileInfo;
    ULONG Depth = 0;
    Index = 2;
    for (;;)
    {
        Entry = UDFDirIndex(Cursor->Dloc->DirIndex, Index);
        if (!Entry)
        {
            if (Cursor == FileInfo)
                return TRUE;
            Index = Cursor->Index + 1;
            Cursor = Cursor->ParentFile;
            --Depth;
            continue;
        }
        PUDF_FILE_INFO Child = Entry->FileInfo;
        if (Child)
        {
            if (KeepDloc)
            {
                // The shared index survives: changing a dot-dot index alone
                // cannot transfer an actual child ParentFile reference.
                if (Child->ParentFile == FileInfo)
                    return FALSE;
            }
            else
            {
                if (Child == FileInfo || Child->Dloc == Dloc ||
                    Child->Dloc == Cursor->Dloc || Child->Index != Index ||
                    !UDFCanRetireOrphan(Cursor, Entry) || Child->Dloc->SDirInfo ||
                    Child->Dloc->DirectoryAppend || Depth == 8 ||
                    ((Child->Dloc->FE_Flags & UDF_FE_FLAG_FREE_DEFERRED) &&
                     (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY)))
                    return FALSE;
                // An orphan carrying an append owner cannot be checked
                // under VcbMutex without inverting the append resource order.
                Cursor = Child;
                Index = 2;
                ++Depth;
                continue;
            }
        }
        ++Index;
    }
}


/*
    This routine creates FileIdent record in destination directory &
    allocates FileEntry with in-ICB zero-sized data
    If it returns status != STATUS_SUCCESS caller should call UDFCleanUpFile__
    for returned pointer *WITHOUT* using UDFCloseFile__
 */
/* An appended name can reserve a deleted, reference-free FID before its
 * initial FE is written. This prevents later growth from exposing stale
 * bytes in the new slot. UNDER_INIT and then the existing FI/FCB owner
 * retain the FE; scalar/batched publication commits it before the valid FID.
 * Keep the immediate initial write when the reservation cannot be owned.
 */
static BOOLEAN
UDFMayDeferInitialFE(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_FILE_INFO FileInfo, uint32 PartNum)
{
    PUDF_DATALOC_INFO dloc, parentDloc;
    PUDF_FILE_INFO parent;
    PFCB parentFcb;
    PDIR_INDEX_HDR header;
    PDIR_INDEX_ITEM index;
    uint32 frame, rel;

    if (!UDFMayDeferNewCreate(IrpContext, Vcb) ||
        FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH) ||
        FlagOn(Vcb->VcbState, VCB_STATE_REMOVABLE_MEDIA) || !FileInfo || !(dloc = FileInfo->Dloc) ||
        FileInfo->Fcb || FileInfo->RefCount || FileInfo->OpenCount || dloc->LinkRefCount ||
        dloc->CommonFcb || !FlagOn(dloc->FE_Flags, UDF_FE_FLAG_UNDER_INIT) ||
        !FlagOn(dloc->FE_Flags, UDF_FE_FLAG_FE_MODIFIED) || !dloc->FileEntry ||
        !UDFCanStageFileEntry(Vcb, FileInfo) || dloc->DataLoc.Length ||
        dloc->DataLoc.Offset != dloc->FileEntryLen || dloc->FileEntryLen > Vcb->SectorSize ||
        ((icbtag *)(dloc->FileEntry + 1))->fileType != UDF_FILE_TYPE_REGULAR ||
        (((icbtag *)(dloc->FileEntry + 1))->flags & ICB_FLAG_ALLOC_MASK) != ICB_FLAG_AD_IN_ICB ||
        FileInfo->NextLinkedFile != FileInfo || FileInfo->PrevLinkedFile != FileInfo ||
        !(parent = FileInfo->ParentFile) || !(parentDloc = parent->Dloc) ||
        !(parentFcb = parent->Fcb) || parentDloc->CommonFcb != parentFcb ||
        parentFcb->FileInfo != parent || parentFcb->FcbReference <= 0 ||
        !FlagOn(parentFcb->FcbState, FCB_STATE_IN_FCB_TABLE) ||
        !FlagOn(parentFcb->FcbState, UDF_FCB_DIRECTORY | UDF_FCB_ROOT_DIRECTORY) ||
        FlagOn(parentFcb->FcbState, UDF_FCB_DELETED | UDF_FCB_DELETE_ON_CLOSE) ||
        UDFIsAStreamDir(parent) || !(header = parentDloc->DirIndex) ||
        parentDloc->DataLoc.Length < 0 || !parentDloc->DirectoryCommitKnown ||
        parentDloc->DirectoryCommittedLength < 0 ||
        parentDloc->DirectoryCommittedLength > parentDloc->DataLoc.Length || FileInfo->Index < 2 ||
        !FileInfo->FileIdent || FileInfo->FileIdentLen < sizeof(FILE_IDENT_DESC) ||
        FileInfo->FileIdentLen > Vcb->SectorSize || PartNum >= Vcb->PartitionMaps)
        return FALSE;
    if (parentDloc->DataLoc.Offset &&
        (!UDFCanStageFileEntry(Vcb, parent) ||
         parentDloc->DataLoc.Offset != parentDloc->FileEntryLen || !parentDloc->FileEntry ||
         (((icbtag *)(parentDloc->FileEntry + 1))->flags & ICB_FLAG_ALLOC_MASK) !=
             ICB_FLAG_AD_IN_ICB ||
         (uint64)parentDloc->FileEntryLen + (uint64)parentDloc->DataLoc.Length > Vcb->SectorSize))
        return FALSE;
    frame = FileInfo->Index >> UDF_DIR_INDEX_FRAME_SH;
    rel = FileInfo->Index & (UDF_DIR_INDEX_FRAME - 1);
    if (frame >= header->FrameCount ||
        (frame + 1 == header->FrameCount && rel >= header->LastFrameCount))
        return FALSE;
    index = UDFDirIndex(header, FileInfo->Index);
    return index && index->FileInfo == FileInfo &&
           FlagOn(index->FI_Flags, UDF_FI_FLAG_FI_MODIFIED) &&
           index->Length == FileInfo->FileIdentLen &&
           (uint64)index->Offset == (uint64)parentDloc->DataLoc.Length &&
           (uint64)index->Offset >= (uint64)parentDloc->DirectoryCommittedLength &&
           !(index->FileCharacteristics &
             (FILE_DELETED | FILE_PARENT | FILE_DIRECTORY | FILE_METADATA)) &&
           FileInfo->FileIdent->descTag.tagIdent == TID_FILE_IDENT_DESC &&
           FileInfo->FileIdent->fileCharacteristics == index->FileCharacteristics &&
           FileInfo->FileIdent->icb.extLocation.partitionReferenceNum == PartNum &&
           FileInfo->FileIdent->icb.extLocation.logicalBlockNum ==
               UDFPhysLbaToPart(Vcb, PartNum, dloc->FELoc.Mapping[0].extLocation);
}

static NTSTATUS
UDFReserveInitialFid(PIRP_CONTEXT IrpContext,
                     PVCB Vcb,
                     PUDF_FILE_INFO FileInfo,
                     uint32 PartNum,
                     PBOOLEAN Deferred)
{
    PUDF_FILE_INFO parent = FileInfo->ParentFile;
    PDIR_INDEX_ITEM index;
    PFILE_IDENT_DESC tombstone;
    SIZE_T written = 0;
    uint32 lba, parentPart;
    NTSTATUS status = STATUS_SUCCESS;

    *Deferred = FALSE;
    if (!UDFMayDeferInitialFE(IrpContext, Vcb, FileInfo, PartNum))
        return STATUS_SUCCESS;
    index = UDFDirIndex(parent->Dloc->DirIndex, FileInfo->Index);
    lba = UDFExtentOffsetToLba(Vcb,
                               parent->Dloc->DataLoc.Mapping,
                               index->Offset,
                               NULL,
                               NULL,
                               NULL,
                               NULL);
    parentPart = UDFGetRefPartNumByPhysLba(Vcb, parent->Dloc->FELoc.Mapping[0].extLocation);
    if (parentPart >= Vcb->PartitionMaps)
        return STATUS_FILE_CORRUPT_ERROR;
    if (FileInfo->FileIdentLen < sizeof(FILE_IDENT_DESC))
        return STATUS_SUCCESS; // not a complete FID: immediate FE fallback
    tombstone = MyAllocatePool__(NonPagedPool, FileInfo->FileIdentLen);
    if (!tombstone)
        return STATUS_SUCCESS; // No new state accepted; immediate FE fallback.
    _SEH2_TRY
    {
        RtlCopyMemory(tombstone, FileInfo->FileIdent, FileInfo->FileIdentLen);
        tombstone->fileCharacteristics = FILE_DELETED;
        RtlZeroMemory(&tombstone->icb, sizeof(tombstone->icb));
        UDFSetUpTag(Vcb,
                    &tombstone->descTag,
                    (uint16)FileInfo->FileIdentLen,
                    lba == LBA_OUT_OF_EXTENT ? 0 : UDFPhysLbaToPart(Vcb, parentPart, lba),
                    0);
        status = UDFReserveDirectoryFid(IrpContext,
                                        Vcb,
                                        parent,
                                        index->Offset,
                                        FileInfo->FileIdentLen,
                                        (int8 *)tombstone,
                                        &written,
                                        Deferred);
        if (NT_SUCCESS(status) && *Deferred && written != FileInfo->FileIdentLen)
        {
            *Deferred = FALSE;
            status = STATUS_IO_DEVICE_ERROR;
        }
    }
    _SEH2_FINALLY
    {
        MyFreePool__(tombstone);
    }
    _SEH2_END;
    return status;
}

/* Keep a failed, already indexed create reachable for volume teardown.
 * The reservation and its dirty metadata may have reached disk, so no
 * further FID writes or free-space operations are safe here. */
static VOID
UDFContainFailedCreate(PVCB Vcb, PUDF_FILE_INFO FileInfo, PDIR_INDEX_ITEM Index,
                       NTSTATUS Status)
{
    FileInfo->FileIdent->fileCharacteristics |= FILE_DELETED;
    Index->FileCharacteristics |= FILE_DELETED;
    FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FREE_DEFERRED;
    UDFCowFail(Vcb, Status);
}

static VOID
UDFDiscardPrivateRoot(PVCB Vcb, PUDF_FILE_INFO FileInfo, BOOLEAN WriteAttempted);

NTSTATUS
UDFCreateFile__(IN PIRP_CONTEXT IrpContext,
                IN PVCB Vcb,
                //    IN uint16 AllocMode, // short/long/ext/in-icb  // always in-ICB
                IN BOOLEAN IgnoreCase,
                IN PUNICODE_STRING _fn,
                IN uint32 ExtAttrSz,
                IN uint32 ImpUseLen,
                IN BOOLEAN Extended,
                IN BOOLEAN CreateNew,
                IN OUT PUDF_FILE_INFO DirInfo,
                OUT PUDF_FILE_INFO *_FileInfo)
{
    uint32 l, d;
    uint_di i, j;
    NTSTATUS status = STATUS_SUCCESS;
    LONG_AD FEicb;
    UDF_DIR_SCAN_CONTEXT ScanContext;
    PDIR_INDEX_HDR hDirNdx = DirInfo->Dloc->DirIndex;
    PDIR_INDEX_ITEM DirNdx;
    uint32 LBS = Vcb->SectorSize;
    PUDF_FILE_INFO FileInfo = NULL;
    DIR_INDEX_ITEM StagedIndex;
    PDIR_INDEX_ITEM TargetIndex = NULL;
    PWCHAR PrivateName = NULL, OldName;
    BOOLEAN PrivateCreate = FALSE;
    BOOLEAN IndexPublished = FALSE;
    BOOLEAN Created = FALSE;
    uint8 OldCharacteristics, OldFidCharacteristics;
    *_FileInfo = NULL;
    BOOLEAN undel = FALSE;
    //    BOOLEAN PackDir = FALSE;
    BOOLEAN FEAllocated = FALSE;
    BOOLEAN NewNameAppend = FALSE;
    BOOLEAN InitialFEDeferred = FALSE;
    ULONGLONG NewUniqueId = 0;
    WCHAR AliasBuffer[12];
    UNICODE_STRING Alias;
    BOOLEAN AliasStored = FALSE;

    Alias.Buffer = AliasBuffer;
    Alias.Length = 0;
    Alias.MaximumLength = sizeof(AliasBuffer);

    ValidateFileInfo(DirInfo);
    *_FileInfo = NULL;

    ASSERT(DirInfo->Dloc->FELoc.Mapping[0].extLocation);
    uint32 PartNum = UDFGetRefPartNumByPhysLba(Vcb, DirInfo->Dloc->FELoc.Mapping[0].extLocation);
    if (!hDirNdx)
        return STATUS_NOT_A_DIRECTORY;
    if (!_fn || !_fn->Buffer || !_fn->Length || (_fn->Length % sizeof(WCHAR)) ||
        _fn->Length > 0xffffu - sizeof(WCHAR) || ImpUseLen > 0xfffcu)
        return STATUS_INVALID_PARAMETER;
    i = 0;

    _SEH2_TRY
    {

        // check if exists
        status = UDFFindFile(Vcb, IgnoreCase, FALSE, _fn, DirInfo, &i);
        DirNdx = UDFDirIndex(hDirNdx, i);
        if (NT_SUCCESS(status))
        {
            // file is a Cur(Parent)Dir
            if (i < 2)
                try_return(status = STATUS_ACCESS_DENIED);
            // file deleted
            if (UDFIsDeleted(DirNdx))
            {
                j = 0;
                if (NT_SUCCESS(UDFFindFile(Vcb, IgnoreCase, TRUE, _fn, DirInfo, &j)))
                {
                    i = j;
                    DirNdx = UDFDirIndex(hDirNdx, i);
                    goto CreateBothFound;
                }
                // we needn't allocating new FileIdent inside Dir stream
                // perform 'undel'
                if (DirNdx->FileInfo)
                {
                    //                BrutePoint();
                    status = UDFPretendFileDeleted__(Vcb, DirNdx->FileInfo);
                    if (!NT_SUCCESS(status))
                        try_return(status = STATUS_FILE_DELETED);
                }
                else
                {
                    undel = TRUE;
                }
                //            BrutePoint();
                goto CreateUndel;
            }
        CreateBothFound:
            // file already exists
            if (CreateNew)
            {
                try_return(status = STATUS_ACCESS_DENIED);
            }
            // try to open it
            BrutePoint();
            status = UDFOpenFile__(IrpContext, Vcb, IgnoreCase, TRUE, _fn, DirInfo, _FileInfo, &i);
            //        *_FileInfo = FileInfo; // OpenFile__ has already done it, so update it...
            DirNdx = UDFDirIndex(hDirNdx, i);
            DirNdx->FI_Flags &= ~UDF_FI_FLAG_SYS_ATTR;
            FileInfo = *_FileInfo;
            if (!NT_SUCCESS(status))
            {
                // :(( can't open....
                if (FileInfo && UDFCleanUpFile__(Vcb, FileInfo))
                {
                    MyFreePool__(FileInfo);
                    *_FileInfo = NULL;
                }
                BrutePoint();
                try_return(status);
            }
            // check if we can delete this file
            if (FileInfo->OpenCount || (FileInfo->RefCount > 1))
            {
                BrutePoint();
                UDFCloseFile__(IrpContext, Vcb, FileInfo);
                try_return(status = STATUS_CANNOT_DELETE);
            }
            BrutePoint();
            // remove DIRECTORY flag for the existing overwrite path
            OldCharacteristics = DirNdx->FileCharacteristics;
            OldFidCharacteristics = FileInfo->FileIdent->fileCharacteristics;
            DirNdx->FileCharacteristics &= ~FILE_DIRECTORY;
            FileInfo->FileIdent->fileCharacteristics &= ~FILE_DIRECTORY;
            DirNdx->FI_Flags |= UDF_FI_FLAG_FI_MODIFIED;
            // truncate file size to ZERO
            status = UDFResizeFile__(IrpContext, Vcb, FileInfo, 0);
            if (status == STATUS_PENDING)
                status = STATUS_IO_DEVICE_ERROR;
            if (!NT_SUCCESS(status))
            {
                DirNdx->FileCharacteristics = OldCharacteristics;
                FileInfo->FileIdent->fileCharacteristics = OldFidCharacteristics;
                BrutePoint();
                UDFCloseFile__(IrpContext, Vcb, FileInfo);
                try_return(status);
            }
            // set NORMAL flag
            FileInfo->FileIdent->fileCharacteristics = 0;
            DirNdx->FileCharacteristics = 0;
            // update DeletedFiles counter in Directory... (for PackDir)
            if (undel && NT_SUCCESS(status))
                hDirNdx->DelCount--;
            try_return(status);
        }

    CreateUndel:
        /* Reserve the ID before allocating or publishing a new FE/FID.
         * A failed journal write must leave the namespace untouched. */
        if (UDFIsAStreamDir(DirInfo))
            NewUniqueId = (ULONGLONG)UDFGetFileUID(DirInfo);
        else
        {
            status = UDFAllocateFileUID(IrpContext, Vcb, &NewUniqueId);
            if (!NT_SUCCESS(status))
                try_return(status);
        }

        // allocate FileInfo
        FileInfo = (PUDF_FILE_INFO)MyAllocatePoolTag__(UDF_FILE_INFO_MT,
                                                       sizeof(UDF_FILE_INFO),
                                                       MEM_FE_TAG);
        if (!FileInfo)
            try_return(status = STATUS_INSUFFICIENT_RESOURCES);
        RtlZeroMemory(FileInfo, sizeof(UDF_FILE_INFO));
        FileInfo->NextLinkedFile = FileInfo->PrevLinkedFile = FileInfo;
        PrivateCreate = TRUE;
        /* Windows-style 8.3 alias, unique in this directory and stored in
         * the FID so it never changes. A failure only leaves the name
         * without a stored alias; it does not fail the create. */
        if (!UDFIsAStreamDir(DirInfo) &&
            NT_SUCCESS(UDFGenerateUniqueShortName(Vcb, DirInfo, _fn, &Alias)) && Alias.Length &&
            ImpUseLen < UDF_SHORT_NAME_IMPUSE_LEN)
            ImpUseLen = UDF_SHORT_NAME_IMPUSE_LEN;
        ImpUseLen = (ImpUseLen + 3) & ~((uint32)3);

        // allocate space for FileEntry
        if (!NT_SUCCESS(status = UDFBuildFileEntry(IrpContext,
                                                   Vcb,
                                                   DirInfo,
                                                   FileInfo,
                                                   PartNum,
                                                   ICB_FLAG_AD_IN_ICB,
                                                   ExtAttrSz,
                                                   Extended)))
        {
            BrutePoint();
            try_return(status);
        }
        FEAllocated = TRUE;
        /* Allocate the private in-ICB data map before changing any directory slot. */
        UDFCowDataHintInvalidate(FileInfo->Dloc);
        FileInfo->Dloc->DataLoc.Mapping = UDFExtentToMapping(&FileInfo->Dloc->FELoc.Mapping[0]);
        if (!FileInfo->Dloc->DataLoc.Mapping)
            try_return(status = STATUS_INSUFFICIENT_RESOURCES);
        FileInfo->Dloc->DataLoc.Length = 0;
        FileInfo->Dloc->DataLoc.Offset = FileInfo->Dloc->FileEntryLen;
        FEicb.extLength = LBS;
        ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation);
        FEicb.extLocation.logicalBlockNum =
            UDFPhysLbaToPart(Vcb, PartNum, FileInfo->Dloc->FELoc.Mapping[0].extLocation);
        FEicb.extLocation.partitionReferenceNum = (uint16)PartNum;
        RtlZeroMemory(&(FEicb.impUse), sizeof(FEicb.impUse));

        if (!undel)
        {
            // build FileIdent
            if (!NT_SUCCESS(status = UDFBuildFileIdent(Vcb,
                                                       _fn,
                                                       &FEicb,
                                                       ImpUseLen,
                                                       &(FileInfo->FileIdent),
                                                       &(FileInfo->FileIdentLen))))
                try_return(status);
        }
        else
        {
            // read FileIdent; the read API clips at EOF.
            if (DirNdx->Length < sizeof(FILE_IDENT_DESC) || DirNdx->Length > 0xffffu ||
                DirNdx->Offset > DirInfo->Dloc->DataLoc.Length ||
                DirNdx->Length > (uint64)(DirInfo->Dloc->DataLoc.Length - DirNdx->Offset))
                try_return(status = STATUS_FILE_CORRUPT_ERROR);
            FileInfo->FileIdent =
                (PFILE_IDENT_DESC)MyAllocatePoolTag__(NonPagedPool, DirNdx->Length, MEM_FID_TAG);
            if (!(FileInfo->FileIdent))
                try_return(status = STATUS_INSUFFICIENT_RESOURCES);
            FileInfo->FileIdentLen = DirNdx->Length;
            status = UDFReadFile__(IrpContext, Vcb, DirInfo, DirNdx->Offset,
                                   DirNdx->Length, FALSE, (int8 *)FileInfo->FileIdent);
            if (status == STATUS_PENDING)
                status = STATUS_IO_DEVICE_ERROR;
            if (!NT_SUCCESS(status))
                try_return(status);
            if (FileInfo->FileIdent->descTag.tagIdent != TID_FILE_IDENT_DESC ||
                FileInfo->FileIdent->lengthOfImpUse + FileInfo->FileIdent->lengthFileIdent >
                    DirNdx->Length - sizeof(FILE_IDENT_DESC))
                try_return(status = STATUS_FILE_CORRUPT_ERROR);
            FileInfo->FileIdent->fileCharacteristics = 0;
            FileInfo->FileIdent->icb = FEicb;
            ImpUseLen = FileInfo->FileIdent->lengthOfImpUse;
        }
        if (Alias.Length)
            AliasStored = UDFWriteShortNameImpUse(FileInfo->FileIdent, &Alias);

        // try to find suitable unused FileIdent in DirIndex
        l = FileInfo->FileIdentLen;
        if (undel)
        {
            TargetIndex = DirNdx;
            StagedIndex = *TargetIndex;
            DirNdx = &StagedIndex;
            goto CrF__2;
        }
        // search for suitable unused (deleted) entry to reuse
        if (UDFDirIndexInitScan(DirInfo, &ScanContext, 2))
        {
            while ((DirNdx = UDFDirIndexScan(&ScanContext, NULL)))
            {
                if ((DirNdx->Length == l) && UDFIsDeleted(DirNdx) && !DirNdx->FileInfo)
                {
                    TargetIndex = DirNdx;
                    StagedIndex = *TargetIndex;
                    DirNdx = &StagedIndex;
                    i = ScanContext.i;
                    goto CrF__1;
                }
            }
        }
        // no suitable deleted entry found, append new one
        i = UDFDirIndexGetLastIndex(hDirNdx);

        // append entry
        if (!NT_SUCCESS(status = UDFDirIndexGrow(&(DirInfo->Dloc->DirIndex), 1)))
        {
            try_return(status);
        }

        NewNameAppend = TRUE;
        // init offset of new FileIdent in directory Data extent
        hDirNdx = DirInfo->Dloc->DirIndex;
        if (i - 1)
        {
            DirNdx = UDFDirIndex(hDirNdx, i - 1);
            TargetIndex = UDFDirIndex(hDirNdx, i);
            StagedIndex = *TargetIndex;
            if (DirNdx->Length > MAXULONG - DirNdx->Offset)
                try_return(status = STATUS_FILE_CORRUPT_ERROR);
            StagedIndex.Offset = DirNdx->Offset + DirNdx->Length;
        }
        else
        {
            TargetIndex = UDFDirIndex(hDirNdx, i);
            StagedIndex = *TargetIndex;
            StagedIndex.Offset = 0;
        }
        DirNdx = &StagedIndex;
        // new terminator is recorded by UDFDirIndexGrow()
        if (((d = ((LBS - (DirNdx->Offset + l + DirInfo->Dloc->DataLoc.Offset)) & (LBS - 1))) <
             sizeof(FILE_IDENT_DESC)) &&
            d)
        {
            // insufficient space at the end of last sector for
            // next FileIdent's tag. fill it with ImpUse data

            // generally, all data should be DWORD-aligned, but if it is not so
            // this opearation will help us to avoid glitches
            d = (d + 3) & ~((uint32)3);

            uint32 IUl = FileInfo->FileIdent->lengthOfImpUse;
            uint32 FIl = FileInfo->FileIdent->lengthFileIdent;
            uint32 NewIUl = max(IUl + d, 32);
            d = NewIUl - IUl;
            if (NewIUl > 0xffffu || d > 0xffffu - l)
                try_return(status = STATUS_INVALID_PARAMETER);
            if (!MyReallocPool__((PCHAR)(FileInfo->FileIdent),
                                 l,
                                 (PCHAR *)&(FileInfo->FileIdent),
                                 l + d))
            {
                try_return(status = STATUS_INSUFFICIENT_RESOURCES);
            }

            l += d;

            RtlMoveMemory(((int8 *)(FileInfo->FileIdent + 1)) + NewIUl,
                          ((int8 *)(FileInfo->FileIdent + 1)) + IUl,
                          FIl);

            RtlZeroMemory(((int8 *)(FileInfo->FileIdent + 1)) + IUl, d);

            RtlZeroMemory(((int8 *)(FileInfo->FileIdent + 1)) + NewIUl + FIl,
                          l - sizeof(FILE_IDENT_DESC) - NewIUl - FIl);

            if (!IUl)
            {
                UDFSetEntityID_imp((EntityID *)(FileInfo->FileIdent + 1), UDF_ID_DEVELOPER);
            }

            FileInfo->FileIdent->lengthOfImpUse = (uint16)NewIUl;
            FileInfo->FileIdentLen = l;
        }
        DirNdx->Length = l;
    CrF__1:
        // clone unicode string
        // it  **<<MUST>>**  be allocated with internal memory manager
        if (_fn->Length > 0xffffu - sizeof(WCHAR))
            try_return(status = STATUS_INVALID_PARAMETER);
        PrivateName = (PWCHAR)MyAllocatePoolTag__(UDF_FILENAME_MT,
                                                  _fn->Length + sizeof(WCHAR),
                                                  MEM_FNAMECPY_TAG);
        if (!PrivateName)
            try_return(status = STATUS_INSUFFICIENT_RESOURCES);
        DirNdx->FName.Buffer = PrivateName;
        DirNdx->FName.MaximumLength = _fn->Length + sizeof(WCHAR);
        DirNdx->FName.Length = _fn->Length;
        RtlCopyMemory(DirNdx->FName.Buffer, _fn->Buffer, _fn->Length);
        DirNdx->FName.Buffer[_fn->Length / sizeof(WCHAR)] = 0;
    CrF__2:
        // Reset all flags: stale FI_INTERNAL from deleted entry would
        // hide the new file from enumeration.
        DirNdx->FI_Flags = UDFBuildHashEntry(Vcb, &(DirNdx->FName), &(DirNdx->hashes), HASH_ALL) |
                           UDF_FI_FLAG_FI_MODIFIED;
        if (AliasStored)
            UDFSetDirNdxShortName(DirNdx, &Alias);
        else if (!UDFNeedsShortName(&DirNdx->FName))
            UDFSetDirNdxShortName(DirNdx, NULL);
        // we get here immediately when 'undel' occured
        FileInfo->Index = i;
        ASSERT(!DirNdx->FileInfo);
        DirNdx->FileInfo = FileInfo;
        DirNdx->FileEntryLoc = FEicb.extLocation;
        // mark file as 'deleted' for now
        DirNdx->FileCharacteristics = FILE_DELETED;
        FileInfo->FileIdent->fileCharacteristics |= FILE_DELETED;
        /* All allocation and hashing of the new slot succeeded. The old
         * deleted entry (including its name) remains intact until here. */
        OldName = TargetIndex->FName.Buffer;
        *TargetIndex = StagedIndex;
        DirNdx = TargetIndex;
        IndexPublished = TRUE;
        PrivateName = NULL;
        FileInfo->ParentFile = DirInfo;
        if (!undel && OldName)
            MyFreePool__(OldName);
        // init FileEntry
        UDFSetFileUID(FileInfo, NewUniqueId);
        UDFSetFileSize(FileInfo, 0);
        UDFIncFileLinkCount(FileInfo); // increase to 1
        if (UDFIsAStreamDir(DirInfo))
            ((icbtag *)(FileInfo->Dloc->FileEntry + 1))->flags |= ICB_FLAG_STREAM;
        UDFUpdateCreateTime(Vcb, FileInfo);
        UDFAttributesToUDF(UDFDirIndex(UDFGetDirIndexByFileInfo(FileInfo), FileInfo->Index),
                           FileInfo->Dloc->FileEntry,
                           Vcb->DefaultAttr);
        UDFCowDataHintInvalidate(FileInfo->Dloc);
        FileInfo->Dloc->DataLoc.Mapping[0].extLength &= UDF_EXTENT_LENGTH_MASK;
        FileInfo->Dloc->DataLoc.Modified = TRUE;
        FileInfo->Dloc->FELoc.Mapping[0].extLength &= UDF_EXTENT_LENGTH_MASK;
        /* UDFBuildFileEntry zeroes its sector-sized buffer.  UDFFlushFE below
           writes the complete in-ICB FE sector, including its zero tail, so
           a separate zero-sector write here is immediately overwritten. */
#if 0
        if ((i >= 2) && (DirNdx->FName.Buffer[0] == L'.')) {
            BrutePoint();
        }
#endif

#ifdef UDF_CHECK_DISK_ALLOCATION
        if (/*FileInfo->Fcb &&*/
            (Vcb->BitmapFcb ? UDFIsBitmapBitFree(Vcb,
                                                 FileInfo->Dloc->FELoc.Mapping[0].extLocation -
                                                     Vcb->Partitions[0].PartitionRoot)
                            : UDFGetFreeBit(((uint32 *)(Vcb->FSBM_Bitmap)),
                                            FileInfo->Dloc->FELoc.Mapping[0].extLocation -
                                                Vcb->Partitions[0].PartitionRoot)))
        {

            if (!FileInfo->FileIdent || !(FileInfo->FileIdent->fileCharacteristics & FILE_DELETED))
            {
                AdPrint(("Flushing to Discarded block %x\n",
                         FileInfo->Dloc->FELoc.Mapping[0].extLocation));
                BrutePoint();
            }
        }
#endif // UDF_CHECK_DISK_ALLOCATION

        // make FileIdent valid
        FileInfo->FileIdent->fileCharacteristics = 0;
        DirNdx->FileCharacteristics = 0;
        /* A deferred initial FE remains owned and dirty until the existing
         * scalar or batch FE-before-FID publication boundary. No valid FID
         * may be emitted merely because this private buffer was initialized.
         * Reused slots and unsupported ownership retain the immediate write. */
        status = STATUS_SUCCESS;
        if (NewNameAppend && !undel)
            status = UDFReserveInitialFid(IrpContext, Vcb, FileInfo, PartNum, &InitialFEDeferred);
        if (status == STATUS_PENDING)
            status = STATUS_IO_DEVICE_ERROR;
        if (NT_SUCCESS(status) && InitialFEDeferred)
        {
            FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_NEW_UNPUBLISHED;
            UDF_METADATA_COUNT(Vcb, 60);
        }
        else if (NT_SUCCESS(status))
        {
            status = UDFFlushFE(IrpContext, Vcb, FileInfo, PartNum);
        }
        if (status == STATUS_PENDING)
            status = STATUS_IO_DEVICE_ERROR;
        if (NT_SUCCESS(status) && NewNameAppend && !undel && !UDFIsAStreamDir(DirInfo) &&
            UDFMayDeferNewCreate(IrpContext, Vcb))
        {
            FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_NEW_UNPUBLISHED;
            UDF_METADATA_COUNT(Vcb, 30);
        }
        if (!NT_SUCCESS(status))
            try_return(status);
        UDFCheckSpaceAllocation(Vcb, 0, FileInfo->Dloc->DataLoc.Mapping, AS_USED); // check if used
        status = UDFVolumeWriteFailureStatus(Vcb);
        if (!NT_SUCCESS(status))
            try_return(status);
        UDFReleaseDloc(Vcb, FileInfo->Dloc);
        if (!UDFIsAStreamDir(DirInfo))
            UDFIncFileCounter(Vcb);
        if (!NewNameAppend && hDirNdx->DelCount)
            hDirNdx->DelCount--;
        UDFReferenceFile__(FileInfo);
        *_FileInfo = FileInfo;
        Created = TRUE;
        try_return(status = STATUS_SUCCESS);

    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        if (PrivateCreate && !Created)
        {
            if (PrivateName)
                MyFreePool__(PrivateName);
            if (IndexPublished)
            {
                /* A reservation/FE write may have reached disk. Never free
                 * a sector or FileInfo still named by the published slot. */
                UDFContainFailedCreate(Vcb, FileInfo, TargetIndex,
                    _SEH2_AbnormalTermination() ? STATUS_IO_DEVICE_ERROR : status);
                if (NewNameAppend)
                    DirInfo->Dloc->DirIndex->DelCount++;
            }
            else
            {
                if (NewNameAppend)
                {
                    NTSTATUS truncStatus = UDFDirIndexTrunc(&DirInfo->Dloc->DirIndex, 1);
                    if (!NT_SUCCESS(truncStatus))
                        UDFCowFail(Vcb, truncStatus);
                }
                if (FEAllocated)
                    UDFDiscardPrivateRoot(Vcb, FileInfo, FALSE);
                else if (!FileInfo->Dloc)
                    MyFreePool__(FileInfo);
                else
                    UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
            }
        }
    }
    _SEH2_END
    return status;

} // end UDFCreateFile__()

/*
    This routine reads data from file described by FileInfo
 */
/*__inline
NTSTATUS
UDFReadFile__(
    IN PVCB Vcb,
    IN PUDF_FILE_INFO FileInfo,
    IN int64 Offset,   // offset in extent
    IN SIZE_T Length,
    IN BOOLEAN Direct,
    OUT int8* Buffer,
    OUT PSIZE_T ReadBytes
    )
{
    ValidateFileInfo(FileInfo);

    return UDFReadExtent(Vcb, &(FileInfo->Dloc->DataLoc), Offset, Length,
                         Direct, Buffer, ReadBytes);
} // end UDFReadFile__()*/

/*
    This routine zeros data in file described by FileInfo
 */
__inline NTSTATUS
UDFZeroFile__(IN PIRP_CONTEXT IrpContext,
              IN PVCB Vcb,
              IN PUDF_FILE_INFO FileInfo,
              IN int64 Offset, // offset in extent
              IN SIZE_T Length,
              IN BOOLEAN Direct,
              OUT PSIZE_T ReadBytes)
{
    ValidateFileInfo(FileInfo);

    return UDFZeroExtent__(IrpContext,
                           Vcb,
                           &(FileInfo->Dloc->DataLoc),
                           Offset,
                           Length,
                           Direct,
                           ReadBytes);
} // end UDFZeroFile__()*/

/*
    This routine makes sparse area in file described by FileInfo
 */
__inline NTSTATUS
UDFSparseFile__(IN PIRP_CONTEXT IrpContext,
                IN PVCB Vcb,
                IN PUDF_FILE_INFO FileInfo,
                IN int64 Offset, // offset in extent
                IN SIZE_T Length,
                IN BOOLEAN Direct,
                OUT PSIZE_T ReadBytes)
{
    ValidateFileInfo(FileInfo);

    return UDFSparseExtent__(IrpContext,
                             Vcb,
                             &(FileInfo->Dloc->DataLoc),
                             Offset,
                             Length,
                             Direct,
                             ReadBytes);
} // end UDFSparseFile__()*/

/*
    This routine fills tails of the last sector in extent with ZEROs
 */
NTSTATUS
UDFPadLastSector(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN PEXTENT_INFO ExtInfo)
{
    if (!ExtInfo || !ExtInfo->Mapping || ExtInfo->Length <= 0 ||
        !(ExtInfo->Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK) ||
        !Vcb->SectorSize || Vcb->SectorShift >= 31 ||
        Vcb->SectorSize != (1UL << Vcb->SectorShift) ||
        ExtInfo->Length > MAXLONGLONG - ExtInfo->Offset ||
        (uint64)((ExtInfo->Length + ExtInfo->Offset) >> Vcb->SectorShift) > MAXULONG)
        return STATUS_INVALID_PARAMETER;

    PEXTENT_MAP Extent = ExtInfo->Mapping; // Extent array
    SIZE_T to_write, WrittenBytes;
    uint32 Lba, sect_offs, flags;
    NTSTATUS status;
    // Length should not be zero
    int64 Offset = ExtInfo->Length + ExtInfo->Offset;
    // data is sector-size-aligned, we needn't any padding
    if (Offset && !((uint32)Offset & (Vcb->SectorSize - 1)))
        return STATUS_SUCCESS;
    // get Lba of the last sector
    Lba = UDFExtentOffsetToLba(Vcb, Extent, Offset, &sect_offs, &to_write, &flags, NULL);
    // EOF check. If we have valid ExtInfo this will not happen, but who knows..
    if (Lba == LBA_OUT_OF_EXTENT || !to_write || sect_offs >= Vcb->SectorSize ||
        (flags != EXTENT_RECORDED_ALLOCATED && flags != EXTENT_NOT_RECORDED_ALLOCATED))
        return STATUS_END_OF_FILE;
    /* Never read beyond the one-sector zero buffer, even if the last
     * run contains reserved sectors beyond the logical end. */
    to_write = min(to_write, (SIZE_T)(Vcb->SectorSize - sect_offs));
    if (!Vcb->ZBuffer)
        return STATUS_INVALID_PARAMETER;
    WrittenBytes = 0;
    // write tail
    status = UDFWriteData(IrpContext,
                          Vcb,
                          TRUE,
                          (((int64)Lba) << Vcb->SectorShift) + sect_offs,
                          to_write,
                          FALSE,
                          Vcb->ZBuffer,
                          &WrittenBytes);
    if (status == STATUS_PENDING || (NT_SUCCESS(status) && WrittenBytes != to_write))
        status = STATUS_IO_DEVICE_ERROR;
    return status;
} // UDFPadLastSector()

/*
    This routine updates AllocDesc sequence, FileIdent & FileEntry
    for given file
 */
static NTSTATUS
UDFCloseFile__Internal(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo)
{
    ValidateFileInfo(FileInfo);

    if (!FileInfo)
        return STATUS_SUCCESS;
    if (FileInfo->Index < 2 && (FileInfo->ParentFile) && !UDFIsAStreamDir(FileInfo))
    {
        UDFPrint(("Closing Current or Parent Directory... :-\\\n"));
        if (FileInfo->RefCount)
        {
            InterlockedDecrement((PLONG)&FileInfo->RefCount);
            ASSERT(FileInfo->Dloc);
            if (FileInfo->Dloc)
                InterlockedDecrement((PLONG)&FileInfo->Dloc->LinkRefCount);
#ifdef UDF_DBG
        }
        else
        {
            BrutePoint();
            UDFPrint(("ERROR: Closing unreferenced file!\n"));
#endif // UDF_DBG
        }
        if (FileInfo->ParentFile->OpenCount)
        {
            InterlockedDecrement((PLONG)&FileInfo->ParentFile->OpenCount);
#ifdef UDF_DBG
        }
        else
        {
            BrutePoint();
            UDFPrint(("ERROR: Closing unopened file!\n"));
#endif // UDF_DBG
        }
        return STATUS_SUCCESS;
    }
    PUDF_FILE_INFO DirInfo = FileInfo->ParentFile;
    NTSTATUS status;
    uint32 PartNum;
    if (FileInfo->RefCount)
    {
        InterlockedDecrement((PLONG)&FileInfo->RefCount);
        ASSERT(FileInfo->Dloc);
        if (FileInfo->Dloc)
            InterlockedDecrement((PLONG)&FileInfo->Dloc->LinkRefCount);
#ifdef UDF_DBG
    }
    else
    {
        BrutePoint();
        UDFPrint(("ERROR: Closing unreferenced file!\n"));
#endif // UDF_DBG
    }
    if (DirInfo)
    {
        // validate DirInfo
        ValidateFileInfo(DirInfo);

        if (DirInfo->OpenCount)
        {
            InterlockedDecrement((PLONG)&DirInfo->OpenCount);
#ifdef UDF_DBG
        }
        else
        {
            BrutePoint();
            UDFPrint(("ERROR: Closing unopened file!\n"));
#endif // UDF_DBG
        }
    }
    // If the file has gone (unlinked) we should return STATUS_SUCCESS here.
    if (!FileInfo->Dloc)
        return STATUS_SUCCESS;

    if (FileInfo->RefCount || FileInfo->OpenCount || !(FileInfo->Dloc->FELoc.Mapping))
        return STATUS_SUCCESS;
    if (UDFDeferNewFileMetadata(IrpContext, Vcb, FileInfo))
        return STATUS_SUCCESS;
    /* Cleanup already consumed this FI reference. Its FILE_OBJECT still
     * holds the indexed FCB until IRP_CLOSE; do not immediately undo a
     * proved attribute-only cleanup exception. Final close/flush stay eager. */
    if (UDFCanRetainDirectoryAttributesClose(IrpContext, Vcb, FileInfo))
        return STATUS_SUCCESS;
    status = UDFFlushDirectoryAppend(IrpContext, Vcb, FileInfo);
    if (!NT_SUCCESS(status))
        return status;
    //    ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation);
    PartNum = UDFGetRefPartNumByPhysLba(Vcb, FileInfo->Dloc->FELoc.Mapping[0].extLocation);
    if (PartNum == (uint32)-1)
    {
        UDFPrint(("  Is DELETED ?\n"));
        if (DirInfo)
        {
            PartNum = UDFGetRefPartNumByPhysLba(Vcb, DirInfo->Dloc->FELoc.Mapping[0].extLocation);
        }
        else
        {
            BrutePoint();
        }
    }
#ifdef UDF_CHECK_DISK_ALLOCATION
    if (FileInfo->Fcb &&
        (Vcb->BitmapFcb ? UDFIsBitmapBitFree(Vcb,
                                             FileInfo->Dloc->FELoc.Mapping[0].extLocation -
                                                 Vcb->Partitions[0].PartitionRoot)
                        : UDFGetFreeBit(((uint32 *)(Vcb->FSBM_Bitmap)),
                                        FileInfo->Dloc->FELoc.Mapping[0].extLocation -
                                            Vcb->Partitions[0].PartitionRoot)))
    {

        //ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation);
        if (UDFIsAStreamDir(FileInfo))
        {
            if (!UDFIsSDirDeleted(FileInfo))
            {
                UDFPrint(("  Not DELETED SDir\n"));
                BrutePoint();
            }
            ASSERT(!FileInfo->Dloc->FELoc.Modified);
        }
        else if (!FileInfo->FileIdent || !(FileInfo->FileIdent->fileCharacteristics & FILE_DELETED))
        {
            if (!FileInfo->FileIdent)
            {
                AdPrint(("  No FileIdent\n"));
            }
            if (FileInfo->FileIdent && !(FileInfo->FileIdent->fileCharacteristics & FILE_DELETED))
                AdPrint(("  Not DELETED\n"));
            ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation);
            AdPrint(
                ("Flushing to Discarded block %x\n", FileInfo->Dloc->FELoc.Mapping[0].extLocation));
            BrutePoint();
        }
        else
        {
            UDFCheckSpaceAllocation(Vcb,
                                    0,
                                    FileInfo->Dloc->DataLoc.Mapping,
                                    AS_FREE); // check if free
            UDFCheckSpaceAllocation(Vcb,
                                    0,
                                    FileInfo->Dloc->FELoc.Mapping,
                                    AS_FREE); // check if free
        }
    }
    else
    {
        if (!FileInfo->Dloc->FELoc.Mapping[0].extLocation ||
            (Vcb->BitmapFcb ? UDFIsBitmapBitFree(Vcb,
                                                 FileInfo->Dloc->FELoc.Mapping[0].extLocation -
                                                     Vcb->Partitions[0].PartitionRoot)
                            : UDFGetFreeBit(((uint32 *)(Vcb->FSBM_Bitmap)),
                                            FileInfo->Dloc->FELoc.Mapping[0].extLocation -
                                                Vcb->Partitions[0].PartitionRoot)))
        {
            UDFCheckSpaceAllocation(Vcb,
                                    0,
                                    FileInfo->Dloc->DataLoc.Mapping,
                                    AS_FREE); // check if free
        }
        else
        {
            UDFCheckSpaceAllocation(Vcb,
                                    0,
                                    FileInfo->Dloc->DataLoc.Mapping,
                                    AS_USED); // check if used
        }
    }
#endif // UDF_CHECK_DISK_ALLOCATION

    // we needn't flushing FE & Allocs untill all links are closed...
    if (!FileInfo->Dloc->LinkRefCount)
    {

        // flush pre-allocation charge for directories
        if (FileInfo->Dloc && FileInfo->Dloc->DirIndex)
        {

            if (FileInfo->Dloc->DataLoc.Flags & EXTENT_FLAG_PREALLOCATED)
            {
                FileInfo->Dloc->DataLoc.Flags |= EXTENT_FLAG_CUT_PREALLOCATED;
                UDFCowDataHintInvalidate(FileInfo->Dloc);
                status = UDFResizeExtent(IrpContext,
                                         Vcb,
                                         PartNum,
                                         UDFGetFileSize(FileInfo),
                                         FALSE,
                                         &(FileInfo->Dloc->DataLoc));
                FileInfo->Dloc->DataLoc.Flags &= ~EXTENT_FLAG_CUT_PREALLOCATED;
                if (!NT_SUCCESS(status))
                    return status;
                FileInfo->Dloc->DataLoc.Flags &= ~EXTENT_FLAG_PREALLOCATED;
                AdPrint(("Dir pre-alloc truncated (Close)\n"));
                FileInfo->Dloc->DataLoc.Modified = TRUE;
            }
        }

        if (!NT_SUCCESS(status = UDFFlushFE(IrpContext, Vcb, FileInfo, PartNum)))
        {
            UDFPrint(("Error flushing FE\n"));
            /* A failed FE write is retryable.  Turning its FID into a
             * deletion tombstone would make the file disappear on remount. */
            return status;
        }
    }
    // ... but FI must be updated (if any)
    if (!NT_SUCCESS(status = UDFFlushFI(IrpContext, Vcb, FileInfo, PartNum)))
    {
        UDFPrint(("Error flushing FI\n"));
        return status;
    }
#ifdef UDF_DBG
    //    ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation);
    if ((FileInfo->Dloc->FileEntry->descVersion != 2) &&
        (FileInfo->Dloc->FileEntry->descVersion != 3))
    {
        ASSERT((Vcb->BitmapFcb ? UDFIsBitmapBitFree(Vcb,
                                                    FileInfo->Dloc->FELoc.Mapping[0].extLocation -
                                                        Vcb->Partitions[0].PartitionRoot)
                               : UDFGetFreeBit(((uint32 *)(Vcb->FSBM_Bitmap)),
                                               FileInfo->Dloc->FELoc.Mapping[0].extLocation -
                                                   Vcb->Partitions[0].PartitionRoot)));
    }
#endif // UDF_DBG
    return STATUS_SUCCESS;
} // end UDFCloseFile__Internal()

NTSTATUS
UDFCloseFile__(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_FILE_INFO FileInfo)
{
    NTSTATUS status = UDFCloseFile__Internal(IrpContext, Vcb, FileInfo);
    UDFRememberMetadataWritebackError(IrpContext, Vcb, FileInfo, status);
    return status;
}

/*
    Helper function to handle parent FID updates
*/
static NTSTATUS
UDFUpdateParentFID(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN PUDF_FILE_INFO DirInfo)
{
    NTSTATUS status = STATUS_SUCCESS;
    PFILE_IDENT_DESC fid = NULL;
    PDIR_INDEX_ITEM DirNdx;
    int8 *Buf = NULL;
    uint32 PartNum, ParentLBA;
    SIZE_T WrittenBytes = 0;

    DirNdx = UDFDirIndex(DirInfo->Dloc->DirIndex, 1);
    if (!DirNdx || DirNdx->Length < sizeof(FILE_IDENT_DESC))
        return STATUS_FILE_CORRUPT_ERROR;

    Buf = (int8 *)MyAllocatePool__(NonPagedPool, DirNdx->Length);
    if (!Buf)
        return STATUS_INSUFFICIENT_RESOURCES;

    status = UDFReadFile__(IrpContext, Vcb, DirInfo, DirNdx->Offset, DirNdx->Length, FALSE, Buf);
    if (!NT_SUCCESS(status))
        goto cleanup;

    fid = (PFILE_IDENT_DESC)Buf;
    if (!(fid->fileCharacteristics & FILE_PARENT))
    {
        status = STATUS_FILE_CORRUPT_ERROR;
        goto cleanup;
    }

    ParentLBA = DirInfo->ParentFile->Dloc->FELoc.Mapping[0].extLocation;
    ASSERT(ParentLBA);
    PartNum = UDFGetRefPartNumByPhysLba(Vcb, ParentLBA);
    fid->icb.extLength = Vcb->SectorSize;
    fid->icb.extLocation.logicalBlockNum = UDFPhysLbaToPart(Vcb, PartNum, ParentLBA);
    fid->icb.extLocation.partitionReferenceNum = (uint16)PartNum;
    RtlZeroMemory(&(fid->icb.impUse), sizeof(fid->icb.impUse));

    ((struct FidADImpUse *)&(fid->icb.impUse))->uniqueID =
        (uint32)UDFGetFileUID(DirInfo->ParentFile);

    UDFSetUpTag(Vcb, &fid->descTag, (uint16)DirNdx->Length, fid->descTag.tagLocation, 0);

    status = UDFWriteFile__(IrpContext,
                            Vcb,
                            DirInfo,
                            DirNdx->Offset,
                            DirNdx->Length,
                            FALSE,
                            Buf,
                            &WrittenBytes);
    status = UDFExactWriteStatus(status, WrittenBytes, DirNdx->Length);
    if (!NT_SUCCESS(status))
        goto cleanup;

    DirNdx->FileInfo = DirInfo->ParentFile;
    DirNdx->FileEntryLoc = fid->icb.extLocation;

cleanup:
    MyFreePool__(Buf);
    return status;
}

/* In-place case changes cannot enlarge the FID or change its layout.
 * Prepare all potentially failing work before modifying the cached name. */
static NTSTATUS
UDFRenameCaseOnly(PVCB Vcb, PDIR_INDEX_ITEM Entry, PUNICODE_STRING Name)
{
    PUDF_FILE_INFO Owner;
    PFILE_IDENT_DESC Ident;
    SIZE_T Nlen, IUl;
    uint8 *CS0;
    HASH_ENTRY Hashes;

    if (!Name || !Name->Buffer || !Name->Length || !Entry || !(Owner = Entry->FileInfo) ||
        !(Ident = Owner->FileIdent) || Owner->FileIdentLen < sizeof(*Ident) ||
        !Entry->FName.Buffer || Name->Length != Entry->FName.Length ||
        Name->Length > Entry->FName.MaximumLength ||
        Entry->FName.MaximumLength - Name->Length < sizeof(WCHAR))
        return STATUS_OBJECT_NAME_INVALID;
    IUl = Ident->lengthOfImpUse;
    if (IUl + Ident->lengthFileIdent > Owner->FileIdentLen - sizeof(*Ident))
        return STATUS_FILE_CORRUPT_ERROR;
    Hashes = Entry->hashes;
    UDFBuildHashEntry(Vcb, Name, &Hashes, HASH_ALL);
    // A case-only change keeps the already assigned 8.3 alias.
    if ((Entry->FI_Flags & UDF_FI_FLAG_SHORT_NAME) && Entry->ShortNameLength)
        Hashes.hDos = Entry->hashes.hDos;
    UDFCompressUnicode(Name, &CS0, &Nlen);
    if (!CS0)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (Nlen != Ident->lengthFileIdent)
    {
        MyFreePool__(CS0);
        return STATUS_OBJECT_NAME_INVALID;
    }
    RtlCopyMemory(((uint8 *)(Ident + 1)) + IUl, CS0, Nlen);
    RtlCopyMemory(Entry->FName.Buffer, Name->Buffer, Name->Length);
    Entry->FName.Buffer[Name->Length / sizeof(WCHAR)] = 0;
    Entry->hashes = Hashes;
    Entry->FI_Flags |= UDF_FI_FLAG_FI_MODIFIED;
    MyFreePool__(CS0);
    return STATUS_SUCCESS;
}

/*
    This routine moves file from DirInfo1 to DirInfo2 & renames it to fn
 */
NTSTATUS
UDFRenameMoveFile__(IN PIRP_CONTEXT IrpContext,
                    IN PVCB Vcb,
                    IN BOOLEAN IgnoreCase,
                    IN OUT BOOLEAN *Replace, // replace if destination file exists
                    IN PUNICODE_STRING fn,   // destination
                    IN OUT PUDF_FILE_INFO DirInfo1,
                    IN OUT PUDF_FILE_INFO DirInfo2,
                    IN OUT PUDF_FILE_INFO FileInfo // source (opened)
)
{
    PUDF_FILE_INFO FileInfo2;
    NTSTATUS status;
    PDIR_INDEX_ITEM DirNdx1;
    PDIR_INDEX_ITEM DirNdx2;
    uint_di i, j;
    BOOLEAN Recovery = FALSE;
    BOOLEAN SameFE = FALSE;
    uint32 NTAttr = 0;
    long_ad SrcIcb;

    // validate FileInfo
    ValidateFileInfo(DirInfo1);
    ValidateFileInfo(DirInfo2);
    ValidateFileInfo(FileInfo);
    if (FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_NEW_UNPUBLISHED)
    {
        status = UDFFlushFile__(IrpContext, Vcb, FileInfo, 0);
        if (!NT_SUCCESS(status))
            return status;
    }

    i = j = 0;
    if (DirInfo1 == DirInfo2)
    {
        if (NT_SUCCESS(status = UDFFindFile(Vcb, IgnoreCase, TRUE, fn, DirInfo2, &j)) &&
            (j == FileInfo->Index))
        {
            return UDFRenameCaseOnly(Vcb, UDFDirIndex(DirInfo2->Dloc->DirIndex, j), fn);
        }
    }

    // PHASE 0
    // try to create new FileIdent & FileEntry in Dir2

RenameRetry:
    if (!NT_SUCCESS(status = UDFCreateFile__(IrpContext,
                                             Vcb,
                                             IgnoreCase,
                                             fn,
                                             UDFGetFileEALength(FileInfo),
                                             0,
                                             (FileInfo->Dloc->FileEntry->tagIdent ==
                                              TID_EXTENDED_FILE_ENTRY),
                                             TRUE,
                                             DirInfo2,
                                             &FileInfo2)))
    {
        if (FileInfo2)
        {
            if (UDFCleanUpFile__(Vcb, FileInfo2) & UDF_FREE_FILEINFO)
                MyFreePool__(FileInfo2);
            else
                return status;
        }
        if (status == STATUS_ACCESS_DENIED)
        {
            // try to recover >;->
            if ((*Replace) && !Recovery)
            {
                Recovery = TRUE;
                status = UDFOpenFile__(IrpContext,
                                       Vcb,
                                       IgnoreCase,
                                       TRUE,
                                       fn,
                                       DirInfo2,
                                       &FileInfo2,
                                       NULL);
                if (!NT_SUCCESS(status))
                {

                    goto cleanup_and_abort_rename;
                }
                // file opened successfully
                ;
                status = UDFDoesOSAllowFileToBeTargetForRename__(FileInfo2);

                if (!NT_SUCCESS(status))
                {

                    UDFCloseFile__(IrpContext, Vcb, FileInfo2);
                    goto cleanup_and_abort_rename;
                }

                // TODO: Refactor — don't use UDFCreateFile__ in rename path.
                // Use direct FID unlink + create link instead.
                // Quick fix: if target's Dloc == source's Dloc, the internal open got the
                // wrong file (shared Dloc bug). Unlink would destroy the source data.
                if (FileInfo2->Dloc == FileInfo->Dloc)
                {

                    UDFCloseFile__(IrpContext, Vcb, FileInfo2);
                    status = STATUS_ACCESS_DENIED;
                    goto cleanup_and_abort_rename;
                }
                status = UDFUnlinkFile__(IrpContext, Vcb, FileInfo2, TRUE);

                // Mark FCB as deleted to prevent it from going into delayed close queue
                if (FileInfo2->Fcb)
                {

                    FileInfo2->Fcb->FcbState |= UDF_FCB_DELETED;
                }
                UDFCloseFile__(IrpContext, Vcb, FileInfo2);

                if (UDFCleanUpFile__(Vcb, FileInfo2))
                {

                    MyFreePool__(FileInfo2);
                    FileInfo2 = NULL;
                    if (SameFE)
                        return status;
                }
                else
                {
                    // we get here if the FileInfo has associated
                    // system-specific Fcb
                    // Such fact means that not all system references
                    // has already gone (except Linked file case)

                    // Note: After UDFUnlinkFile__ link count is 0, which is expected
                    // Only return ACCESS_DENIED if unlink itself failed
                    if (!NT_SUCCESS(status))
                        status = STATUS_ACCESS_DENIED;
                }

                if (NT_SUCCESS(status))
                    goto RenameRetry;
            cleanup_and_abort_rename:

                if (FileInfo2 && UDFCleanUpFile__(Vcb, FileInfo2))
                {
                    MyFreePool__(FileInfo2);
                    FileInfo2 = NULL;
                }
            }
            else
            {
                status = STATUS_OBJECT_NAME_COLLISION;
            }
        }
        return status;
    }
    // update pointers
    DirNdx1 = UDFDirIndex(DirInfo1->Dloc->DirIndex, i = FileInfo->Index);
    DirNdx2 = UDFDirIndex(DirInfo2->Dloc->DirIndex, j = FileInfo2->Index);

    // copy file attributes to newly created FileIdent
    NTAttr = UDFAttributesToNT(DirNdx1, FileInfo->Dloc->FileEntry);
    FileInfo2->FileIdent->fileVersionNum = FileInfo->FileIdent->fileVersionNum;
    SrcIcb = FileInfo->FileIdent->icb;
    // unlink source FileIdent
    if (!NT_SUCCESS(status = UDFUnlinkFile__(IrpContext, Vcb, FileInfo, FALSE)))
    {
        // kill newly created entry
        UDFFlushFile__(IrpContext, Vcb, FileInfo2, 0);
        UDFUnlinkFile__(IrpContext, Vcb, FileInfo2, TRUE);
        UDFCloseFile__(IrpContext, Vcb, FileInfo2);
        if (UDFCleanUpFile__(Vcb, FileInfo2) & UDF_FREE_FILEINFO)
            MyFreePool__(FileInfo2);
        return status;
    }

    // PHASE 1
    // drop all unnecessary info from FileInfo & flush FI

    DirNdx1->FileInfo = NULL;
    ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation);
    UDFFlushFI(IrpContext,
               Vcb,
               FileInfo,
               UDFGetRefPartNumByPhysLba(Vcb, FileInfo->Dloc->FELoc.Mapping[0].extLocation));
    InterlockedExchangeAdd((PLONG) & (DirInfo1->OpenCount), -((LONG)(FileInfo->RefCount)));
    // PHASE 2
    // copy all necessary info from FileInfo to FileInfo2

    FileInfo2->FileIdent->icb = SrcIcb;
    FileInfo2->FileIdent->fileCharacteristics = FileInfo->FileIdent->fileCharacteristics;
    FileInfo2->FileIdent->fileVersionNum = FileInfo->FileIdent->fileVersionNum;
    MyFreePool__(FileInfo->FileIdent);
    FileInfo->FileIdent = NULL;

    // PHASE 3
    // copy all necessary info from FileInfo2 to FileInfo

    DirNdx2->FileInfo = FileInfo;
    DirNdx2->FileCharacteristics = DirNdx1->FileCharacteristics & ~FILE_DELETED;
    DirNdx2->FileEntryLoc = DirNdx1->FileEntryLoc;
    DirNdx2->FI_Flags = (DirNdx1->FI_Flags & ~UDF_FI_FLAG_SYS_ATTR) | UDF_FI_FLAG_FI_MODIFIED;
    InterlockedExchangeAdd((PLONG) & (DirInfo2->OpenCount),
                           FileInfo->RefCount - FileInfo2->RefCount);

    UDFAttributesToUDF(DirNdx2, FileInfo2->Dloc->FileEntry, NTAttr);

    FileInfo->Index = j;
    FileInfo->FileIdent = FileInfo2->FileIdent;
    FileInfo->FileIdentLen = FileInfo2->FileIdentLen;
    FileInfo->ParentFile = DirInfo2;
    FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;

    ((icbtag *)(FileInfo->Dloc->FileEntry + 1))->parentICBLocation =
        ((icbtag *)(FileInfo2->Dloc->FileEntry + 1))->parentICBLocation;

    UDFIncFileLinkCount(FileInfo); // increase to 1

    // UDFCreateFile__ counts every new entry like a file but,
    // UDFUnlinkFile__ removes dir and old parent link
    if (UDFIsADirectory(FileInfo))
    {
        UDFDecFileCounter(Vcb);
        UDFIncDirCounter(Vcb);
        UDFIncFileLinkCount(DirInfo2);

        if (DirInfo1 != DirInfo2)
        {
            status = UDFUpdateParentFID(IrpContext, Vcb, FileInfo);
            if (!NT_SUCCESS(status))
            {

                UDFPrint(("UDFRenameMoveFile__: Updating parent FID failed: %08lx\n", status));
            }
        }
    }

    //    UDFUpdateModifyTime(Vcb, FileInfo);

    // PHASE 4
    // drop all unnecessary info from FileInfo2

    // Skip if UDFUnlinkFile__ already freed the FE via free allocation path
    if (FileInfo2->Dloc->FELoc.Mapping[0].extLocation)
    {
        UDFFreeFESpace(Vcb, DirInfo2, &(FileInfo2->Dloc->FELoc));
    }
    UDFUnlinkDloc(Vcb, FileInfo2->Dloc);
    UDFDecFileLinkCount(FileInfo2);

    FileInfo2->Dloc->FE_Flags &= ~UDF_FE_FLAG_FE_MODIFIED;
    /*    MyFreePool__(FileInfo2->Dloc->FileEntry);
    FileInfo2->Dloc->FileEntry = NULL;*/
    FileInfo2->ParentFile = NULL;
    FileInfo2->FileIdent = NULL;
    FileInfo2->RefCount = 0;
    FileInfo2->Dloc->LinkRefCount = 0;
    ASSERT(FileInfo2->Dloc->DataLoc.Mapping);
    UDFCowDataHintInvalidate(FileInfo2->Dloc);
    FileInfo2->Dloc->DataLoc.Mapping[0].extLocation = 0;
    FileInfo2->Dloc->DataLoc.Mapping[0].extLength = 0;

    if (UDFCleanUpFile__(Vcb, FileInfo2) & UDF_FREE_FILEINFO)
        MyFreePool__(FileInfo2);
    else
    {
        // The live FI has already moved. Keep the uncertain placeholder and
        // quarantine the volume; the caller must finish updating the LCB.
        Vcb->FcbDetachFailed = TRUE;
        UDFCowFail(Vcb, STATUS_CANNOT_DELETE);
    }

    // return 'delete target' status
    (*Replace) = Recovery;

    return STATUS_SUCCESS;
} // end UDFRenameMoveFile__()

/*
    This routine transforms zero-sized file to directory
 */
NTSTATUS
UDFRecordDirectory__(IN PIRP_CONTEXT IrpContext,
                     IN PVCB Vcb,
                     IN OUT PUDF_FILE_INFO DirInfo // source (opened)
)
{
    NTSTATUS status;
    LONG_AD FEicb;
    UDF_FILE_INFO FileInfo;
    UDF_DATALOC_INFO Dloc;
    UNICODE_STRING PName;
    uint32 PartNum;
    SIZE_T WrittenBytes = 0;
    PDIR_INDEX_ITEM CurDirNdx;
    uint32 lba, ParentLBA, TagLoc;

    // validate DirInfo
    ValidateFileInfo(DirInfo);
    if (DirInfo->ParentFile && UDFIsAStreamDir(DirInfo->ParentFile))
        return STATUS_ACCESS_DENIED;
    // file should be empty
    if (UDFGetFileSize(DirInfo))
    {
        if (DirInfo->FileIdent && (DirInfo->FileIdent->fileCharacteristics & FILE_DIRECTORY))
            return STATUS_FILE_IS_A_DIRECTORY;
        return STATUS_NOT_A_DIRECTORY;
    }
    if (DirInfo->Dloc->DirIndex)
        return STATUS_FILE_IS_A_DIRECTORY;
    // create empty DirIndex
    if (DirInfo->FileIdent)
        DirInfo->FileIdent->fileCharacteristics |= FILE_DIRECTORY;
    // FID of subdir parent counts as a link to the parent
    UDFIncFileLinkCount(DirInfo->ParentFile);
    if ((CurDirNdx = UDFDirIndex(UDFGetDirIndexByFileInfo(DirInfo), DirInfo->Index)))
        CurDirNdx->FileCharacteristics |= FILE_DIRECTORY;
    ((icbtag *)(DirInfo->Dloc->FileEntry + 1))->fileType = UDF_FILE_TYPE_DIRECTORY;
    // init temporary FileInfo
    RtlZeroMemory(&FileInfo, sizeof(UDF_FILE_INFO));
    RtlZeroMemory(&Dloc, sizeof(Dloc));
    FileInfo.Dloc = &Dloc;
    FileInfo.Dloc->FileEntry = DirInfo->ParentFile->Dloc->FileEntry;
    FileInfo.Dloc->FileEntryLen = DirInfo->ParentFile->Dloc->FileEntryLen;
    FileInfo.Dloc->DataLoc = DirInfo->Dloc->DataLoc;
    FileInfo.Dloc->FELoc = DirInfo->Dloc->FELoc;
    FileInfo.ParentFile = DirInfo;
    // prepare FileIdent for 'parent Dir'
    lba = DirInfo->Dloc->FELoc.Mapping[0].extLocation;
    ASSERT(lba);
    PartNum = UDFGetRefPartNumByPhysLba(Vcb, lba);
    TagLoc = UDFPhysLbaToPart(Vcb, PartNum, lba);
    ParentLBA = DirInfo->ParentFile->Dloc->FELoc.Mapping[0].extLocation;
    ASSERT(ParentLBA);
    PartNum = UDFGetRefPartNumByPhysLba(Vcb, ParentLBA);
    FEicb.extLength = Vcb->SectorSize;
    FEicb.extLocation.logicalBlockNum = UDFPhysLbaToPart(Vcb, PartNum, ParentLBA);
    FEicb.extLocation.partitionReferenceNum = (uint16)PartNum;
    RtlZeroMemory(&(FEicb.impUse), sizeof(FEicb.impUse));
    ((struct FidADImpUse *)&(FEicb.impUse))->uniqueID = (uint32)UDFGetFileUID(DirInfo->ParentFile);
    PName.Buffer = (PWCH)L"";
    PName.Length = (PName.MaximumLength = sizeof(L"")) - sizeof(WCHAR);
    if (!NT_SUCCESS(status = UDFBuildFileIdent(Vcb,
                                               &PName,
                                               &FEicb,
                                               0,
                                               &(FileInfo.FileIdent),
                                               &(FileInfo.FileIdentLen))))
        return status;
    FileInfo.FileIdent->fileCharacteristics |= FILE_PARENT;
    if (!UDFIsAStreamDir(DirInfo))
    {
        FileInfo.FileIdent->fileCharacteristics |= FILE_DIRECTORY;
    }
    UDFDecFileCounter(Vcb);
    UDFIncDirCounter(Vcb);
    // init structure
    UDFSetUpTag(Vcb, &(FileInfo.FileIdent->descTag), (uint16)(FileInfo.FileIdentLen), TagLoc, 0);
    FileInfo.Dloc->DataLoc.Flags |= EXTENT_FLAG_VERIFY; // for metadata
    // flush
    status = UDFWriteFile__(IrpContext,
                            Vcb,
                            DirInfo,
                            0,
                            FileInfo.FileIdentLen,
                            FALSE,
                            (int8 *)(FileInfo.FileIdent),
                            &WrittenBytes);
    //    status = UDFFlushFI(Vcb, &FileInfo, PartNum);

    ASSERT(UDFGetFileSize(DirInfo) <= UDFGetExtentLength(DirInfo->Dloc->DataLoc.Mapping));

    status = UDFExactWriteStatus(status, WrittenBytes, FileInfo.FileIdentLen);
    MyFreePool__(FileInfo.FileIdent);
    if (!NT_SUCCESS(status))
        return status;
    if (CurDirNdx)
        CurDirNdx->FileCharacteristics = DirInfo->FileIdent->fileCharacteristics;
    return UDFIndexDirectory(IrpContext, Vcb, DirInfo);
} // end UDFRecordDirectory__()

/* The dense physical bitmap is normally checkpointed after the namespace.
 * Truncation is the exception: before making an old extent allocatable in
 * RAM, persist FREE for exactly its released bits.  While the bitmap lock is
 * held, write and barrier the shortened FE.  A cut on either side of that FE
 * then has either an old owner with a referenced-free bit (repairable from a
 * complete graph), or no old owner.  Never publish unrelated RAM allocations
 * early by flushing the whole bitmap here. */
static NTSTATUS
UDFTruncatePrefreeRange(PIRP_CONTEXT IrpContext,
                        PVCB Vcb,
                        uint32 BitmapLba,
                        uint32 FirstLbn,
                        uint32 Blocks,
                        int8 *Sector,
                        PBOOLEAN PossiblyModified)
{
    const uint32 SectorBytes = Vcb->SectorSize;
    const uint32 BitmapBytes = Vcb->FSBM_ByteCount;
    const uint32 DataOffset = sizeof(SPACE_BITMAP_DESC);
    NTSTATUS status;
    SIZE_T written;

    if (FirstLbn >= Vcb->FSBM_BitCount || Blocks > Vcb->FSBM_BitCount - FirstLbn)
        return STATUS_FILE_CORRUPT_ERROR;
    while (Blocks)
    {
        uint32 byteOffset = FirstLbn >> 3;
        uint32 sectorOffset = (DataOffset + byteOffset) % SectorBytes;
        uint32 sectorIndex = (DataOffset + byteOffset) / SectorBytes;
        uint32 bits = min(Blocks, (SectorBytes - sectorOffset) * 8 - (FirstLbn & 7));
        uint32 j;
        BOOLEAN changed = FALSE;

        if (byteOffset >= BitmapBytes || ((FirstLbn + bits - 1) >> 3) >= BitmapBytes)
            return STATUS_FILE_CORRUPT_ERROR;
        status = UDFReadSectors(IrpContext, Vcb, FALSE, BitmapLba + sectorIndex, 1, FALSE, Sector);
        if (!NT_SUCCESS(status))
            return status;
        for (j = 0; j < bits; ++j)
        {
            uint32 bit = FirstLbn + j;
            uint8 *byte = (uint8 *)Sector + ((DataOffset + (bit >> 3)) % SectorBytes);
            uint8 mask = (uint8)(1U << (bit & 7));
            if (!(*byte & mask))
            {
                *byte |= mask;
                changed = TRUE;
            }
        }
        if (changed)
        {
            written = 0;
            *PossiblyModified = TRUE;
            status = UDFWriteSectors(IrpContext,
                                     Vcb,
                                     FALSE,
                                     BitmapLba + sectorIndex,
                                     1,
                                     FALSE,
                                     Sector,
                                     &written);
            if (!NT_SUCCESS(status))
                return status;
            if (written != SectorBytes)
                return STATUS_IO_DEVICE_ERROR;
        }
        FirstLbn += bits;
        Blocks -= bits;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
UDFTruncatePrefreeMap(PIRP_CONTEXT IrpContext,
                      PVCB Vcb,
                      uint32 BitmapLba,
                      PEXTENT_MAP Map,
                      uint64 KeepBytes,
                      uint32 FeLba,
                      int8 *Sector,
                      PBOOLEAN PossiblyModified)
{
    uint64 offset = 0;
    uint32 i;
    for (i = 0; Map && (Map[i].extLength & UDF_EXTENT_LENGTH_MASK); ++i)
    {
        uint32 bytes = Map[i].extLength & UDF_EXTENT_LENGTH_MASK;
        uint32 blocks = (bytes + Vcb->SectorSize - 1) >> Vcb->SectorShift;
        uint32 keep = 0;
        uint32 first;
        NTSTATUS status;

        if (KeepBytes > offset)
        {
            uint64 within = min((uint64)bytes, KeepBytes - offset);
            keep = (uint32)((within + Vcb->SectorSize - 1) >> Vcb->SectorShift);
        }
        offset += bytes;
        if ((Map[i].extLength >> 30) == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
            continue;
        if (keep >= blocks)
            continue;
        if (!Map[i].extLocation || Map[i].extLocation < Vcb->Partitions[0].PartitionRoot)
            return STATUS_FILE_CORRUPT_ERROR;
        /* The FE can be the first entry of an in-ICB transition.  It is
         * never a released data or allocation-descriptor block. */
        first = Map[i].extLocation + keep;
        if (first == FeLba)
        {
            first++;
            keep++;
        }
        if (keep >= blocks)
            continue;
        if (first <= FeLba && FeLba < Map[i].extLocation + blocks)
            return STATUS_NOT_SUPPORTED;
        if (UDFPhysLbaToMetadata(Vcb, first) != LBA_OUT_OF_EXTENT ||
            UDFPhysLbaToMetadata(Vcb, Map[i].extLocation + blocks - 1) != LBA_OUT_OF_EXTENT)
            return STATUS_NOT_SUPPORTED;
        status = UDFTruncatePrefreeRange(IrpContext,
                                         Vcb,
                                         BitmapLba,
                                         first - Vcb->Partitions[0].PartitionRoot,
                                         blocks - keep,
                                         Sector,
                                         PossiblyModified);
        if (!NT_SUCCESS(status))
            return status;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
UDFTruncatePrefree(PIRP_CONTEXT IrpContext,
                   PVCB Vcb,
                   PUDF_FILE_INFO FileInfo,
                   int64 NewLength,
                   PBOOLEAN PossiblyModified)
{
    uint32 bitmapLba, feLba, partNum;
    uint32 i;
    uint64 keep;
    uint16 ident;
    NTSTATUS status;
    int8 *sector;
    PSPACE_BITMAP_DESC desc;
    BOOLEAN switchToIcb;

    if (Vcb->CDR_Mode || Vcb->BitmapFcb || !Vcb->FSBM_Bitmap || !Vcb->FSBM_OldBitmap ||
        Vcb->SectorSize != 512 || !Vcb->PartitionMaps ||
        Vcb->Partitions[0].PartitionType == UDF_METADATA_MAP25 ||
        !FileInfo->Dloc->DataLoc.Mapping ||
        (FileInfo->Dloc->DataLoc.Flags & EXTENT_FLAG_PREALLOCATED))
        return STATUS_NOT_SUPPORTED;
    partNum = 0;
    feLba = FileInfo->Dloc->FELoc.Mapping[0].extLocation;
    bitmapLba = Vcb->Partitions[partNum].PartitionRoot + Vcb->Partitions[partNum].UspaceBitmap;
    sector = (int8 *)MyAllocatePool__(NonPagedPool, Vcb->SectorSize);
    if (!sector)
        return STATUS_INSUFFICIENT_RESOURCES;
    status = UDFReadTagged(IrpContext,
                           Vcb,
                           sector,
                           bitmapLba,
                           Vcb->Partitions[partNum].UspaceBitmap,
                           &ident);
    if (!NT_SUCCESS(status))
        goto done;
    desc = (PSPACE_BITMAP_DESC)sector;
    /* The descriptor's CRC may cover the two size fields, but it must not
     * cover bitmap payload bytes changed by these sector writes. */
    if (ident != TID_SPACE_BITMAP_DESC ||
        desc->descTag.descCRCLength > sizeof(SPACE_BITMAP_DESC) - sizeof(tag) ||
        desc->numOfBits != Vcb->FSBM_BitCount || desc->numOfBytes < Vcb->FSBM_ByteCount)
    {
        status = STATUS_NOT_SUPPORTED;
        goto done;
    }

    switchToIcb = NewLength <= (int64)(Vcb->SectorSize - FileInfo->Dloc->FileEntryLen) &&
                  ((((PFILE_ENTRY)FileInfo->Dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK) !=
                   ICB_FLAG_AD_IN_ICB);
    /* An external AD chain may be shortened by UDFBuildAllocDescs during
     * the FE flush, after this prefree scan.  Handle the all-released ICB
     * conversion, but refuse a partial shrink until its exact AD delta can
     * be included in the same transaction. */
    if (!switchToIcb && FileInfo->Dloc->AllocLoc.Mapping)
    {
        PEXTENT_MAP map = FileInfo->Dloc->AllocLoc.Mapping;
        for (i = 0; map[i].extLength & UDF_EXTENT_LENGTH_MASK; ++i)
        {
            if ((map[i].extLength >> 30) != EXTENT_NOT_RECORDED_NOT_ALLOCATED &&
                (map[i].extLocation != feLba ||
                 (map[i].extLength & UDF_EXTENT_LENGTH_MASK) > Vcb->SectorSize))
            {
                status = STATUS_NOT_SUPPORTED;
                goto done;
            }
        }
    }
    keep = switchToIcb ? 0 : (uint64)FileInfo->Dloc->DataLoc.Offset + (uint64)NewLength;
    status = UDFTruncatePrefreeMap(IrpContext,
                                   Vcb,
                                   bitmapLba,
                                   FileInfo->Dloc->DataLoc.Mapping,
                                   keep,
                                   feLba,
                                   sector,
                                   PossiblyModified);
    if (!NT_SUCCESS(status))
        goto done;
    if (switchToIcb && FileInfo->Dloc->AllocLoc.Mapping)
        status = UDFTruncatePrefreeMap(IrpContext,
                                       Vcb,
                                       bitmapLba,
                                       FileInfo->Dloc->AllocLoc.Mapping,
                                       0,
                                       feLba,
                                       sector,
                                       PossiblyModified);
done:
    MyFreePool__(sector);
    return status;
}

/* This is the old in-memory resize body.  The public wrapper below orders
 * physical frees with the on-disk bitmap and the shortened FE. */
static NTSTATUS
UDFResizeFileUnordered__(IN PIRP_CONTEXT IrpContext,
                         IN PVCB Vcb,
                         IN OUT PUDF_FILE_INFO FileInfo,
                         IN int64 NewLength)
{
    SIZE_T WrittenBytes;
    NTSTATUS status;
    uint32 PartNum;
    int8 *OldInIcb = NULL;
    PEXTENT_MAP NewMap = NULL;
    BOOLEAN MutationStarted = FALSE;

    UDFPrint(("UDFResizeFile__: FI %x, -> %I64x\n", FileInfo, NewLength));
    ValidateFileInfo(FileInfo);
    //    ASSERT(FileInfo->RefCount >= 1);

    status = UDFFlushDirectoryAppend(IrpContext, Vcb, FileInfo);
    if (!NT_SUCCESS(status))
        return status;

    if ((NewLength >> Vcb->SectorShift) > Vcb->TotalAllocUnits)
    {
        UDFPrint(("STATUS_DISK_FULL\n"));
        return STATUS_DISK_FULL;
    }
    if (NewLength == FileInfo->Dloc->DataLoc.Length)
        return STATUS_SUCCESS;
    UDFCowDataForgetPrivate(FileInfo->Dloc);
    UDFCowDataHintInvalidate(FileInfo->Dloc);
    if (FileInfo->ParentFile && (FileInfo->Index >= 2))
    {
        UDFDirIndex(FileInfo->ParentFile->Dloc->DirIndex, FileInfo->Index)->FI_Flags &=
            ~UDF_FI_FLAG_SYS_ATTR;
    }
    if (NewLength > FileInfo->Dloc->DataLoc.Length)
    {
        // grow file
        return UDFWriteFile__(IrpContext, Vcb, FileInfo, NewLength, 0, FALSE, NULL, &WrittenBytes);
    }
    // truncate file
    if (NewLength <= (Vcb->SectorSize - FileInfo->Dloc->FileEntryLen))
    {
        // check if we are already in IN_ICB mode
        if ((((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->icbTag.flags & ICB_FLAG_ALLOC_MASK) !=
            ICB_FLAG_AD_IN_ICB)
        {
            if (!FileInfo->Dloc->FELoc.Mapping || !FileInfo->Dloc->DataLoc.Mapping ||
                FileInfo->Dloc->DataLoc.Mapping == FileInfo->Dloc->FELoc.Mapping ||
                (FileInfo->Dloc->AllocLoc.Mapping &&
                 (FileInfo->Dloc->AllocLoc.Mapping == FileInfo->Dloc->FELoc.Mapping ||
                  FileInfo->Dloc->AllocLoc.Mapping == FileInfo->Dloc->DataLoc.Mapping)))
                return STATUS_FILE_CORRUPT_ERROR;
            _SEH2_TRY
            {
                // read data from old location
                if (NewLength)
                {
                    OldInIcb = (int8 *)MyAllocatePool__(NonPagedPool, (uint32)NewLength);
                    if (!OldInIcb)
                        try_return(status = STATUS_INSUFFICIENT_RESOURCES);
                    status = UDFReadExtent(IrpContext,
                                           Vcb,
                                           &FileInfo->Dloc->DataLoc,
                                           0,
                                           (uint32)NewLength,
                                           FALSE,
                                           OldInIcb);
                    if (status == STATUS_PENDING)
                        status = STATUS_IO_DEVICE_ERROR;
                    if (!NT_SUCCESS(status))
                        try_return(status);
                }
                else
                {
                    OldInIcb = NULL;
                }
                // allocate storage for new mapping
                NewMap = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                                          2 * sizeof(EXTENT_MAP),
                                                          MEM_EXTMAP_TAG);
                if (!NewMap)
                    try_return(status = STATUS_INSUFFICIENT_RESOURCES);
                RtlZeroMemory(NewMap, 2 * sizeof(EXTENT_MAP));
                NewMap[0] = FileInfo->Dloc->FELoc.Mapping[0];
                // free old location...
                MutationStarted = TRUE;
                if (FileInfo->Dloc->DataLoc.Mapping[0].extLocation !=
                    FileInfo->Dloc->FELoc.Mapping[0].extLocation)
                {
                    ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation);
                mark_data_map_0:
                    UDFMarkSpaceAsXXX(Vcb,
                                      FileInfo->Dloc,
                                      FileInfo->Dloc->DataLoc.Mapping,
                                      AS_DISCARDED); // free
                }
                else
                {
                    if ((FileInfo->Dloc->DataLoc.Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK) >
                        Vcb->SectorSize)
                    {
                        BrutePoint();
                        UDFCowDataHintInvalidate(FileInfo->Dloc);
                        FileInfo->Dloc->DataLoc.Mapping[0].extLength -= Vcb->SectorSize;
                        FileInfo->Dloc->DataLoc.Mapping[0].extLocation += 1;
                        goto mark_data_map_0;
                    }
                    UDFMarkSpaceAsXXX(Vcb,
                                      FileInfo->Dloc,
                                      &(FileInfo->Dloc->DataLoc.Mapping[1]),
                                      AS_DISCARDED); // free
                }
                if (FileInfo->Dloc->AllocLoc.Mapping)
                {
                    if ((FileInfo->Dloc->AllocLoc.Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK) >
                        Vcb->SectorSize)
                    {
                        FileInfo->Dloc->AllocLoc.Mapping[0].extLength -= Vcb->SectorSize;
                        FileInfo->Dloc->AllocLoc.Mapping[0].extLocation += 1;
                        UDFMarkSpaceAsXXX(Vcb,
                                          FileInfo->Dloc,
                                          FileInfo->Dloc->AllocLoc.Mapping,
                                          AS_DISCARDED); // free
                    }
                    else
                    {
                        UDFMarkSpaceAsXXX(Vcb,
                                          FileInfo->Dloc,
                                          &(FileInfo->Dloc->AllocLoc.Mapping[1]),
                                          AS_DISCARDED); // free
                    }
                    MyFreePool__(FileInfo->Dloc->AllocLoc.Mapping);
                }
                MyFreePool__(FileInfo->Dloc->DataLoc.Mapping);
                FileInfo->Dloc->AllocLoc.Mapping = NULL;
                FileInfo->Dloc->AllocLoc.Length = 0;
                FileInfo->Dloc->AllocLoc.Offset = 0;
                FileInfo->Dloc->AllocLoc.Modified = TRUE;
                // switch to IN_ICB mode
                ((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->icbTag.flags &= ~ICB_FLAG_ALLOC_MASK;
                ((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->icbTag.flags |= ICB_FLAG_AD_IN_ICB;
                // Set embedded data flag since file is now in ICB mode
                // Fcb may be NULL during directory operations (FCB not yet created)
                if (FileInfo->Fcb)
                {
                    FileInfo->Fcb->FcbState |= UDF_FCB_EMBEDDED_DATA;
                }
                // init new data location descriptors
                FileInfo->Dloc->DataLoc.Mapping = NewMap;
                NewMap = NULL;
                FileInfo->Dloc->DataLoc.Length = NewLength;
                FileInfo->Dloc->DataLoc.Offset = FileInfo->Dloc->FileEntryLen;
                // write data to new location
                if (OldInIcb)
                {
                    WrittenBytes = 0;
                    status = UDFWriteFileData(IrpContext,
                                              Vcb,
                                              FileInfo,
                                              0,
                                              (uint32)NewLength,
                                              FALSE,
                                              OldInIcb,
                                              &WrittenBytes);
                    status = UDFExactWriteStatus(status, WrittenBytes, (SIZE_T)NewLength);
                }
                else
                {
                    status = STATUS_SUCCESS;
                }
                FileInfo->Dloc->DataLoc.Modified = TRUE;
            try_exit:
                NOTHING;
            }
            _SEH2_FINALLY
            {
                if (OldInIcb)
                    MyFreePool__(OldInIcb);
                if (NewMap)
                    MyFreePool__(NewMap);
                if (MutationStarted && (_SEH2_AbnormalTermination() || !NT_SUCCESS(status)))
                    UDFCowFail(Vcb, _SEH2_AbnormalTermination() ? STATUS_IO_DEVICE_ERROR : status);
            }
            _SEH2_END;
            if (!NT_SUCCESS(status))
                return status;
        }
        else
        {
            // just modify Length field
            FileInfo->Dloc->DataLoc.Length = NewLength;
            status = STATUS_SUCCESS;
        }
    }
    else
    {
        // resize extent
        ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation);
        PartNum = UDFGetRefPartNumByPhysLba(Vcb, FileInfo->Dloc->FELoc.Mapping[0].extLocation);
        if (Vcb->MetadataFileInfo && PartNum == Vcb->MetadataRef && !UDFIsADirectory(FileInfo))
            PartNum = Vcb->MetadataPhysRef;
        status =
            UDFResizeExtent(IrpContext, Vcb, PartNum, NewLength, FALSE, &FileInfo->Dloc->DataLoc);
        FileInfo->Dloc->DataLoc.Modified = TRUE;
        FileInfo->Dloc->AllocLoc.Modified = TRUE;
    }
    if (NT_SUCCESS(status))
    {
        UDFSetFileSize(FileInfo, NewLength);
    }

    ASSERT(UDFGetFileSize(FileInfo) <= UDFGetExtentLength(FileInfo->Dloc->DataLoc.Mapping));

    return status;
} // end UDFResizeFile__()

NTSTATUS
UDFResizeFile__(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_FILE_INFO FileInfo, int64 NewLength)
{
    NTSTATUS status;
    uint32 partNum;
    SIZE_T entries;
    PEXTENT_MAP released;
    BOOLEAN possiblyModified = FALSE;
    BOOLEAN txnInitialized = FALSE;

    if (!FileInfo || !FileInfo->Dloc || NewLength < 0)
        return STATUS_INVALID_PARAMETER;
    if (!FileInfo->Dloc->FileEntry || FileInfo->Dloc->FileEntryLen > Vcb->SectorSize ||
        FileInfo->Dloc->DataLoc.Length < 0)
        return STATUS_FILE_CORRUPT_ERROR;
    if (!FileInfo->Dloc->DataLoc.Mapping ||
        NewLength >= FileInfo->Dloc->DataLoc.Length ||
        Vcb->Cow || // frees already wait for a committed checkpoint
        UDFIsADirectory(FileInfo) || (FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_NEW_UNPUBLISHED))
        return UDFResizeFileUnordered__(IrpContext, Vcb, FileInfo, NewLength);

    /* No other allocator may see the freed RAM bits before the old FE is
     * durable.  This resource is recursively exclusive for calls below. */
    status = UDFDrainNewFileData(IrpContext, Vcb, FileInfo);
    if (!NT_SUCCESS(status))
        return status;
    status = UDFOpenIntegrityForWrite(IrpContext, Vcb, FALSE);
    if (!NT_SUCCESS(status))
        return status;
    entries = UDFGetMappingLength(FileInfo->Dloc->DataLoc.Mapping) / sizeof(EXTENT_MAP) +
              UDFGetMappingLength(FileInfo->Dloc->AllocLoc.Mapping) / sizeof(EXTENT_MAP) + 4;
    if (entries > 65536 || entries > ((SIZE_T)-1) / sizeof(EXTENT_MAP))
        return UDFResizeFileUnordered__(IrpContext, Vcb, FileInfo, NewLength);
    released = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                                entries * sizeof(EXTENT_MAP),
                                                MEM_EXTMAP_TAG);
    if (!released)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(released, entries * sizeof(EXTENT_MAP));
    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    _SEH2_TRY
    {
        if (Vcb->TruncateTxnOwner)
        {
            status = STATUS_NOT_SUPPORTED;
        }
        else
        {
            Vcb->TruncateTxnReleased = released;
            Vcb->TruncateTxnCapacity = (ULONG)(entries - 1);
            Vcb->TruncateTxnCount = 0;
            Vcb->TruncateTxnError = STATUS_SUCCESS;
            txnInitialized = TRUE;
            status = UDFTruncatePrefree(IrpContext, Vcb, FileInfo, NewLength, &possiblyModified);
            if (status == STATUS_NOT_SUPPORTED && !possiblyModified)
            {
                /* The ordered free only covers some layouts (no metadata
                 * partition, ADs in the FE block, ...). For the others,
                 * shrink the way every other release frees space instead of
                 * failing the truncate: an overwrite-open of such a file
                 * returned STATUS_NOT_SUPPORTED to the caller. */
                status = UDFResizeFileUnordered__(IrpContext, Vcb, FileInfo, NewLength);
                possiblyModified = TRUE;
            }
            else
            {
                if (NT_SUCCESS(status))
                {
                    possiblyModified = TRUE;
                    status = UDFBarrierFlushDevice(Vcb->TargetDeviceObject);
                }
                if (NT_SUCCESS(status))
                {
                    Vcb->TruncateTxnOwner = PsGetCurrentThread();
                    status = UDFResizeFileUnordered__(IrpContext, Vcb, FileInfo, NewLength);
                }
            }
        }
        if (NT_SUCCESS(status) && !NT_SUCCESS(Vcb->TruncateTxnError))
            status = Vcb->TruncateTxnError;
        if (NT_SUCCESS(status))
        {
            partNum = UDFGetRefPartNumByPhysLba(Vcb, FileInfo->Dloc->FELoc.Mapping[0].extLocation);
            if (partNum == (uint32)-1)
                status = STATUS_FILE_CORRUPT_ERROR;
            else
                status = UDFFlushFE(IrpContext, Vcb, FileInfo, partNum);
        }
        if (NT_SUCCESS(status) && !NT_SUCCESS(Vcb->TruncateTxnError))
            status = Vcb->TruncateTxnError;
        if (NT_SUCCESS(status))
            status = UDFBarrierFlushDevice(Vcb->TargetDeviceObject);
        if (txnInitialized)
        {
            Vcb->TruncateTxnOwner = NULL;
            released[Vcb->TruncateTxnCount].extLength = 0;
            released[Vcb->TruncateTxnCount].extLocation = 0;
            if (NT_SUCCESS(status) && Vcb->TruncateTxnCount)
                UDFMarkSpaceAsXXX(Vcb, FileInfo->Dloc, released, AS_DISCARDED);
        }
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination() || (!NT_SUCCESS(status) && possiblyModified))
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
        if (txnInitialized)
        {
            Vcb->TruncateTxnOwner = NULL;
            Vcb->TruncateTxnReleased = NULL;
            Vcb->TruncateTxnCapacity = 0;
            Vcb->TruncateTxnCount = 0;
        }
        UDFReleaseResource(&(Vcb->BitMapResource1));
        MyFreePool__(released);
    }
    _SEH2_END;
    return status;
}

/*
    This routine loads VAT.
 */
static NTSTATUS
UDFOpenVatCandidate(PIRP_CONTEXT IrpContext, PVCB Vcb, lb_addr *Location)
{
    PUDF_FILE_INFO FileInfo;
    NTSTATUS Status;
    if (Vcb->VatFileInfo || FlagOn(Vcb->ResidualStreamClosed | Vcb->ResidualStreamFailed, 4))
        return STATUS_FILE_CORRUPT_ERROR;
    FileInfo = (PUDF_FILE_INFO)MyAllocatePoolTag__(UDF_FILE_INFO_MT,
                                                  sizeof(UDF_FILE_INFO), MEM_VATFINF_TAG);
    if (!FileInfo)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(FileInfo, sizeof(UDF_FILE_INFO));
    Vcb->VatFileInfo = FileInfo;
    SetFlag(Vcb->ResidualStreamClosed, 4);
    SetFlag(Vcb->ResidualStreamFailed, 4);
    Status = UDFOpenRootFile__(IrpContext, Vcb, Location, FileInfo);
    if (Status == STATUS_PENDING)
        return STATUS_IO_DEVICE_ERROR;
    if (!NT_SUCCESS(Status))
    {
        if (FileInfo->Dloc || FileInfo->RefCount || FileInfo->OpenCount)
            return Status;
        MyFreePool__(FileInfo);
        Vcb->VatFileInfo = NULL;
    }
    ClearFlag(Vcb->ResidualStreamClosed, 4);
    ClearFlag(Vcb->ResidualStreamFailed, 4);
    return Status;
}

static BOOLEAN
UDFVatGeometryValid(PVCB Vcb, uint32 Root, uint32 TableBytes)
{
    return Vcb->FSBM_BitCount &&
           Vcb->FSBM_BitCount <= ((SIZE_T)-1) / sizeof(uint32) &&
           Vcb->FSBM_BitCount <= (uint32)-1 - Root &&
           Vcb->NWA >= Root && Vcb->NWA - Root <= Vcb->FSBM_BitCount &&
           !(TableBytes % sizeof(uint32)) &&
           TableBytes / sizeof(uint32) <= Vcb->FSBM_BitCount;
}

NTSTATUS
UDFLoadVAT(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN uint32 PartNdx)
{
    lb_addr VatFELoc;
    NTSTATUS status;
    PUDF_FILE_INFO VatFileInfo;
    uint32 len, i = 0, j, to_read;
    uint32 Offset;
    uint32 root;
    int64 FileSize;
    uint16 PartNum;
    //    uint32 VatFirstLba = 0;
    int8 *VatOldData;
    uint32 VatLba[6] = {Vcb->SessionEndLba,
                        Vcb->SessionEndLba - 2,
                        Vcb->SessionEndLba - 3,
                        Vcb->SessionEndLba - 5,
                        Vcb->SessionEndLba - 7,
                        0};

    if (FlagOn(Vcb->ResidualStreamClosed | Vcb->ResidualStreamFailed, 4))
        return STATUS_FILE_CORRUPT_ERROR;
    if (Vcb->Vat)
        return STATUS_SUCCESS;
    if (Vcb->VatFileInfo)
        return STATUS_FILE_CORRUPT_ERROR;
    if (!Vcb->CDR_Mode)
        return STATUS_SUCCESS;
    // disable VAT for now. We'll reenable it if VAT is successfuly loaded
    Vcb->CDR_Mode = FALSE;
    PartNum = Vcb->Partitions[PartNdx].PartitionNum;
    root = Vcb->Partitions[PartNdx].PartitionRoot;

    if ((Vcb->LastTrackNum > 1) &&
        (Vcb->SessionEndLba == Vcb->TrackMap[Vcb->LastTrackNum - 1].LastLba))
    {
        UDFPrint(("Hardware Read-only volume\n"));
        Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
    }

    // A candidate can attach a shared Dloc before returning failure.
    // Retry only when no ownership was acquired; never reuse that object.
    VatFELoc.partitionReferenceNum = PartNum;
    for (;;)
    {
        VatFELoc.logicalBlockNum = UDFPhysLbaToPart(Vcb, PartNum, VatLba[i]);
        status = UDFOpenVatCandidate(IrpContext, Vcb, &VatFELoc);
        if (NT_SUCCESS(status))
            break;
        if (Vcb->VatFileInfo || FlagOn(Vcb->ResidualStreamFailed, 4) ||
            status == STATUS_FILE_CORRUPT_ERROR || status == STATUS_CRC_ERROR ||
            status == STATUS_INSUFFICIENT_RESOURCES || !VatLba[++i])
            return status;
    }
    VatFileInfo = Vcb->VatFileInfo;
    FileSize = UDFGetFileSize(VatFileInfo);
    if (FileSize < 0 || FileSize > (int64)(uint32)-1)
    {
        status = STATUS_FILE_CORRUPT_ERROR;
        goto err_vat_15;
    }
    len = (uint32)FileSize;
    if (Vcb->Partitions[PartNdx].PartitionType == UDF_VIRTUAL_MAP15)
    {
        // load Vat 1.50 header
        UDFPrint(("Load VAT 1.50\n"));
        if (len < sizeof(struct VirtualAllocationTable15) ||
            ((icbtag *)(VatFileInfo->Dloc->FileEntry + 1))->fileType != UDF_FILE_TYPE_VAT15)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            goto err_vat_15;
        }
        Offset = 0;
        to_read = len - sizeof(struct VirtualAllocationTable15);

        Vcb->minUDFReadRev = Vcb->minUDFWriteRev = Vcb->maxUDFWriteRev = 0x0150;

        Vcb->numFiles = Vcb->numDirs = -1;
    }
    else if (Vcb->Partitions[PartNdx].PartitionType == UDF_VIRTUAL_MAP20)
    {
        // load Vat 2.00 header
        UDFPrint(("Load VAT 2.00\n"));
        struct VirtualAllocationTable20 *Buf;
        if (((icbtag *)(VatFileInfo->Dloc->FileEntry + 1))->fileType != UDF_FILE_TYPE_VAT20)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            goto err_vat_15;
        }
        if (len < sizeof(struct VirtualAllocationTable20))
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            goto err_vat_15;
        }
        Buf = (struct VirtualAllocationTable20 *)
            MyAllocatePool__(NonPagedPool, sizeof(struct VirtualAllocationTable20));
        if (!Buf)
            goto err_vat_15_2;
        /* Read the header before using it (it used to be read from an
         * uninitialized buffer, after freeing it). */
        status = UDFReadFile__(IrpContext,
                               Vcb,
                               VatFileInfo,
                               0,
                               sizeof(struct VirtualAllocationTable20),
                               FALSE,
                               (int8 *)Buf);
        if (!NT_SUCCESS(status) || Buf->lengthHeader < sizeof(struct VirtualAllocationTable20) ||
            Buf->lengthHeader > len)
        {
            MyFreePool__(Buf);
            if (NT_SUCCESS(status))
                status = STATUS_FILE_CORRUPT_ERROR;
            goto err_vat_15;
        }
        Offset = Buf->lengthHeader;
        to_read = len - Offset;

        Vcb->minUDFReadRev = Buf->minReadRevision;
        Vcb->minUDFWriteRev = Buf->minWriteRevision;
        Vcb->maxUDFWriteRev = Buf->maxWriteRevision;

        Vcb->numFiles = Buf->numFIDSFiles;
        Vcb->numDirs = Buf->numFIDSDirectories;
        MyFreePool__(Buf);
    }
    else
    {
        // unknown (or wrong) VAT format
        UDFPrint(("unknown (or wrong) VAT format\n"));
        status = STATUS_FILE_CORRUPT_ERROR;
        goto err_vat_15;
    }
    if (!UDFVatGeometryValid(Vcb, root, to_read))
    {
        status = STATUS_FILE_CORRUPT_ERROR;
        goto err_vat_15;
    }
    // Read before publishing the mapping: error cleanup must not relocate
    // through an uninitialized VAT array.
    VatOldData = (int8 *)DbgAllocatePool(PagedPool, len);
    if (!VatOldData)
        goto err_vat_15_2;
    status = UDFReadFile__(IrpContext, Vcb, VatFileInfo, 0, len, FALSE, VatOldData);
    if (!NT_SUCCESS(status))
    {
        DbgFreePool(VatOldData);
        goto err_vat_15;
    }
    Vcb->Vat = (uint32 *)DbgAllocatePool(NonPagedPool, (SIZE_T)Vcb->FSBM_BitCount * sizeof(uint32));
    if (!Vcb->Vat)
    {
        DbgFreePool(VatOldData);
        goto err_vat_15_2;
    }
    {
        // initialize VAT
        // !!! NOTE !!!
        // Both VAT copies - in-memory & on-disc
        // contain _relative_ addresses
        len = Vcb->NWA - root;
        for (i = 0; i < len; i++)
        {
            Vcb->Vat[i] = i;
        }
        RtlCopyMemory(Vcb->Vat, VatOldData + Offset, to_read);
        Vcb->InitVatCount = Vcb->VatCount = to_read / sizeof(uint32);
        Vcb->VatPartNdx = PartNdx;
        Vcb->CDR_Mode = TRUE;
        Vcb->PhysicalFreeCountValid = FALSE;
        len = Vcb->VatCount;
        RtlFillMemory(&(Vcb->Vat[Vcb->NWA - root]),
                      (Vcb->FSBM_BitCount - (Vcb->NWA - root)) * sizeof(uint32),
                      0xff);
        // sync VAT and FSBM (bitmap is LBN-indexed)
        for (i = 0; i < len; i++)
        {
            if (Vcb->Vat[i] == UDF_VAT_FREE_ENTRY)
            {
                if (Vcb->BitmapFcb)
                {
                    UDFPinBitmapPage(Vcb, i);
                    RtlSetBits(&Vcb->BitmapRtl, i - Vcb->BitmapPageStartLbn, 1);
                    UDFDirtyBitmapPage(Vcb);
                }
                else
                {
                    UDFSetFreeBit(Vcb->FSBM_Bitmap, i);
                }
            }
        }
        UDFUnpinBitmapPage(Vcb);
        len = root + Vcb->FSBM_BitCount; // end of partition in PSN (bitmap is LBN-indexed)
        // "pre-format" reserved area
        for (i = Vcb->NWA; i < len;)
        {
            for (j = 0; (j < PACKETSIZE_UDF) && (i < len); j++, i++)
            {
                ULONG lbn_pf = i - root;
                if (Vcb->BitmapFcb)
                {
                    UDFPinBitmapPage(Vcb, lbn_pf);
                    RtlSetBits(&Vcb->BitmapRtl, lbn_pf - Vcb->BitmapPageStartLbn, 1);
                    UDFDirtyBitmapPage(Vcb);
                }
                else
                {
                    UDFSetFreeBit(Vcb->FSBM_Bitmap, lbn_pf);
                }
            }
            for (j = 0; (j < 7) && (i < len); j++, i++)
            {
                ULONG lbn_pf = i - root;
                if (Vcb->BitmapFcb)
                {
                    UDFPinBitmapPage(Vcb, lbn_pf);
                    RtlClearBits(&Vcb->BitmapRtl, lbn_pf - Vcb->BitmapPageStartLbn, 1);
                    UDFDirtyBitmapPage(Vcb);
                }
                else
                {
                    UDFSetUsedBit(Vcb->FSBM_Bitmap, lbn_pf);
                }
            }
        }
        UDFUnpinBitmapPage(Vcb);
        DbgFreePool(VatOldData);
    }
    return status;

err_vat_15_2:
    status = STATUS_INSUFFICIENT_RESOURCES;
err_vat_15:
    UDFCloseResidualStream(IrpContext, Vcb, &Vcb->VatFileInfo, 4);
    return status;
} // end UDFLoadVAT()

NTSTATUS
UDFOpenMetadataFile(IN PIRP_CONTEXT IrpContext,
                    IN PVCB Vcb,
                    IN uint32 PhysRef,
                    IN uint32 FELbn,
                    IN uint8 FileType,
                    IN ULONG Bit,
                    OUT PUDF_FILE_INFO *FileInfo)
{
    NTSTATUS status;
    PUDF_FILE_INFO fi;
    lb_addr FELoc;

    if (*FileInfo || FlagOn(Vcb->ResidualStreamClosed | Vcb->ResidualStreamFailed, Bit))
        return STATUS_FILE_CORRUPT_ERROR;

    fi = (PUDF_FILE_INFO)MyAllocatePoolTag__(UDF_FILE_INFO_MT,
                                             sizeof(UDF_FILE_INFO),
                                             MEM_VATFINF_TAG);

    if (!fi)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(fi, sizeof(UDF_FILE_INFO));
    fi->NextLinkedFile = fi->PrevLinkedFile = fi;

    FELoc.partitionReferenceNum = (uint16)PhysRef;
    FELoc.logicalBlockNum = FELbn;

    // Publish before the engine can attach a Dloc or consume a reference.
    // Interrupted or partially initialized opens are not safe to replay.
    *FileInfo = fi;
    SetFlag(Vcb->ResidualStreamClosed, Bit);
    SetFlag(Vcb->ResidualStreamFailed, Bit);
    status = UDFOpenRootFile__(IrpContext, Vcb, &FELoc, fi);
    if (status == STATUS_PENDING)
        return STATUS_IO_DEVICE_ERROR;
    if (!NT_SUCCESS(status))
    {
        if (!fi->Dloc && !fi->RefCount && !fi->OpenCount)
        {
            MyFreePool__(fi);
            *FileInfo = NULL;
            ClearFlag(Vcb->ResidualStreamClosed, Bit);
            ClearFlag(Vcb->ResidualStreamFailed, Bit);
        }
        // A partially initialized Dloc can still be shared or under init.
        // Leave its owner for failed-volume containment, not a second open.
        return status;
    }
    ClearFlag(Vcb->ResidualStreamClosed, Bit);
    ClearFlag(Vcb->ResidualStreamFailed, Bit);

    if (((icbtag *)((fi->Dloc->FileEntry) + 1))->fileType != FileType)
    {
        UDFPrint(("UDFOpenMetadataFile: unexpected type at %x got %x, expected %x\n",
                  FELbn,
                  ((icbtag *)((fi->Dloc->FileEntry) + 1))->fileType,
                  FileType));
        // Successful open, invalid type: the common owner retirement path
        // will close this reference exactly once.
        return STATUS_FILE_CORRUPT_ERROR;
    }
    return STATUS_SUCCESS;
}

BOOLEAN
UDFReleaseMetadata(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
{
    // Parser failure and dismount share the same reference retirement.
    if (!UDFCloseResidualStream(IrpContext, Vcb, &Vcb->MetadataBitmapFileInfo, 8) ||
        !UDFCloseResidualStream(IrpContext, Vcb, &Vcb->MetadataMirrorFileInfo, 16) ||
        !UDFCloseResidualStream(IrpContext, Vcb, &Vcb->MetadataFileInfo, 32))
        return FALSE;

    if (Vcb->MetadataBitmap)
    {
        DbgFreePool(Vcb->MetadataBitmap);
        Vcb->MetadataBitmap = NULL;
    }
    if (Vcb->MetadataPendingAlloc)
    {
        DbgFreePool(Vcb->MetadataPendingAlloc);
        Vcb->MetadataPendingAlloc = NULL;
    }

    Vcb->MetadataBitCount = 0;
    Vcb->MetadataFreeCount = 0;
    Vcb->MetadataHint = 0;
    Vcb->MetadataBitmapModified = FALSE;
    Vcb->MetadataBitmapByteCount = 0;
    return TRUE;
}

NTSTATUS
UDFLoadMetadata(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN uint32 PartNdx)
{
    NTSTATUS status;
    PSPACE_BITMAP_DESC Sbd;
    uint32 i, len, n, PhysRef = (uint32)-1;

    if (Vcb->MetadataFileInfo)
    {
        return STATUS_SUCCESS;
    }

    for (i = 0; i < Vcb->PartitionMaps; i++)
    {
        if ((Vcb->Partitions[i].PartitionNum == Vcb->Partitions[PartNdx].PartitionNum) &&
            ((Vcb->Partitions[i].PartitionType == UDF_TYPE1_MAP15) ||
             (Vcb->Partitions[i].PartitionType == UDF_SPARABLE_MAP15)))
        {
            PhysRef = i;
            break;
        }
    }

    if (PhysRef == (uint32)-1)
    {
        UDFPrint(("UDFLoadMetadata: metadata map physical partition not found\n"));
        return STATUS_DISK_CORRUPT_ERROR;
    }

    Vcb->MetadataPhysRef = PhysRef;

    status = UDFOpenMetadataFile(IrpContext,
                                 Vcb,
                                 PhysRef,
                                 Vcb->MetadataFELoc,
                                 UDF_FILE_TYPE_METADATA,
                                 32,
                                 &Vcb->MetadataFileInfo);

    if (!NT_SUCCESS(status))
    {
        UDFPrint(("UDFLoadMetadata: failed to load metadata: %x\n", status));
        goto err_metadata;
    }

    Vcb->Partitions[PartNdx].PartitionLen =
        (uint32)(UDFGetFileSize(Vcb->MetadataFileInfo) >> Vcb->SectorShift);

    status = UDFOpenMetadataFile(IrpContext,
                                 Vcb,
                                 PhysRef,
                                 Vcb->MetadataMirrorFELoc,
                                 UDF_FILE_TYPE_METADATA_MIRROR,
                                 16,
                                 &Vcb->MetadataMirrorFileInfo);
    if (!NT_SUCCESS(status))
    {
        UDFPrint(("UDFLoadMetadata: failed to load metadata mirror: %x\n", status));
        goto err_metadata;
    }

    if (Vcb->MetadataBitmapFELoc != 0xFFFFFFFF)
    {
        status = UDFOpenMetadataFile(IrpContext,
                                     Vcb,
                                     PhysRef,
                                     Vcb->MetadataBitmapFELoc,
                                     UDF_FILE_TYPE_METADATA_BITMAP,
                                     8,
                                     &Vcb->MetadataBitmapFileInfo);
        if (!NT_SUCCESS(status))
        {
            UDFPrint(("UDFLoadMetadata: failed to load metadata bitmap: %x\n", status));
            goto err_metadata;
        }

        len = (uint32)UDFGetFileSize(Vcb->MetadataBitmapFileInfo);
        if (len < sizeof(SPACE_BITMAP_DESC))
        {
            status = STATUS_DISK_CORRUPT_ERROR;
            goto err_metadata;
        }

        Sbd = (PSPACE_BITMAP_DESC)DbgAllocatePool(NonPagedPool, len);
        if (!Sbd)
        {
            status = STATUS_INSUFFICIENT_RESOURCES;
            goto err_metadata;
        }

        status =
            UDFReadFile__(IrpContext, Vcb, Vcb->MetadataBitmapFileInfo, 0, len, FALSE, (int8 *)Sbd);
        if (NT_SUCCESS(status) && ((Sbd->descTag.tagIdent != TID_SPACE_BITMAP_DESC) ||
                                   (Sbd->numOfBytes > len - sizeof(SPACE_BITMAP_DESC)) ||
                                   (Sbd->numOfBits > Sbd->numOfBytes * 8)))
        {
            UDFPrint(("UDFLoadMetadata: corrupted metadata bitmap: tag %x, %x bits, %x bytes\n",
                      Sbd->descTag.tagIdent,
                      Sbd->numOfBits,
                      Sbd->numOfBytes));
            status = STATUS_DISK_CORRUPT_ERROR;
        }

        if (!NT_SUCCESS(status))
        {
            DbgFreePool(Sbd);
            goto err_metadata;
        }

        Vcb->MetadataBitmap = (PCHAR)DbgAllocatePool(NonPagedPool, Sbd->numOfBytes);
        if (!Vcb->MetadataBitmap)
        {
            DbgFreePool(Sbd);
            status = STATUS_INSUFFICIENT_RESOURCES;
            goto err_metadata;
        }
        Vcb->MetadataPendingAlloc = (PCHAR)DbgAllocatePool(NonPagedPool, Sbd->numOfBytes);
        if (!Vcb->MetadataPendingAlloc)
        {
            DbgFreePool(Sbd);
            status = STATUS_INSUFFICIENT_RESOURCES;
            goto err_metadata;
        }
        RtlZeroMemory(Vcb->MetadataPendingAlloc, Sbd->numOfBytes);

        RtlCopyMemory(Vcb->MetadataBitmap, Sbd + 1, Sbd->numOfBytes);
        Vcb->MetadataBitmapByteCount = Sbd->numOfBytes;
        Vcb->MetadataBitCount = min(Sbd->numOfBits, Vcb->Partitions[PartNdx].PartitionLen);

        DbgFreePool(Sbd);
        for (i = 0, n = 0; i < Vcb->MetadataBitCount; i++)
        {
            if (Vcb->MetadataBitmap[i >> 3] & (1 << (i & 7)))
                n++;
        }
        Vcb->MetadataFreeCount = n;
        Vcb->MetadataHint = 0;
    }

    Vcb->MetadataBitmapModified = FALSE;
    UDFPrint(("UDFLoadMetadata: metadata partition: ref %x, %x blocks, %x free\n",
              PartNdx,
              Vcb->Partitions[PartNdx].PartitionLen,
              Vcb->MetadataFreeCount));

    return STATUS_SUCCESS;

err_metadata:
    UDFReleaseMetadata(IrpContext, Vcb);
    return status;
}

/* Preserve allocation provenance until all synchronous publication stages
 * and the final lower-device barrier have completed without a latched error. */
static NTSTATUS
UDFMetadataBitmapStatus(PVCB Vcb, NTSTATUS Status)
{
    Status = UDFDeleteSyncStatus(Status);
    if (NT_SUCCESS(Status))
        Status = UDFDeleteSyncStatus(UDFVolumeWriteFailureStatus(Vcb));
    if (NT_SUCCESS(Status) && (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
        Status = STATUS_MEDIA_WRITE_PROTECTED;
    return Status;
}

NTSTATUS
UDFFlushMetadataBitmap(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
{
    NTSTATUS status = STATUS_SUCCESS;
    PSPACE_BITMAP_DESC Sbd = NULL;
    int64 fileSize;
    uint32 len, descriptorLba;
    SIZE_T written = 0;
    BOOLEAN writeStarted = FALSE;

    /* Serialize size, pointers, the RAM copy and the disk-only prefree
     * overlay with metadata growth and allocation. The OPEN integrity
     * helper supports recursive ownership of this bitmap resource. */
    if (!UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE))
        return STATUS_CANT_WAIT;
    _SEH2_TRY
    {
        status = UDFMetadataBitmapStatus(Vcb, STATUS_SUCCESS);
        if (!NT_SUCCESS(status) || !Vcb->MetadataBitmapModified)
            goto done_metadata_bitmap;
        if (!Vcb->MetadataBitmap || !Vcb->MetadataPendingAlloc || !Vcb->MetadataBitmapFileInfo ||
            !Vcb->MetadataBitmapFileInfo->Dloc || !Vcb->MetadataBitCount ||
            Vcb->MetadataFreeCount > Vcb->MetadataBitCount ||
            Vcb->MetadataBitCount / 8 + (Vcb->MetadataBitCount % 8 != 0) > Vcb->MetadataBitmapByteCount)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            goto done_metadata_bitmap;
        }
        fileSize = UDFGetFileSize(Vcb->MetadataBitmapFileInfo);
        if (fileSize < (int64)sizeof(SPACE_BITMAP_DESC) || fileSize > MAXULONG ||
            Vcb->MetadataBitmapByteCount > fileSize - sizeof(SPACE_BITMAP_DESC))
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            goto done_metadata_bitmap;
        }
        len = (uint32)fileSize;
        Sbd = (PSPACE_BITMAP_DESC)DbgAllocatePool(NonPagedPool, len);
        if (!Sbd)
        {
            status = STATUS_INSUFFICIENT_RESOURCES;
            goto done_metadata_bitmap;
        }
        status = UDFMetadataBitmapStatus(Vcb, UDFOpenIntegrityForWrite(IrpContext, Vcb, FALSE));
        if (!NT_SUCCESS(status))
            goto done_metadata_bitmap;
        status = UDFMetadataBitmapStatus(Vcb,
            UDFReadFile__(IrpContext, Vcb, Vcb->MetadataBitmapFileInfo, 0, len, FALSE, (int8 *)Sbd));
        if (!NT_SUCCESS(status))
            goto done_metadata_bitmap;
        if (Sbd->descTag.tagIdent != TID_SPACE_BITMAP_DESC ||
            Sbd->numOfBytes > len - sizeof(SPACE_BITMAP_DESC) ||
            Sbd->numOfBits / 8 + (Sbd->numOfBits % 8 != 0) > Sbd->numOfBytes)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            goto done_metadata_bitmap;
        }
        descriptorLba = UDFExtentOffsetToLba(Vcb,
            Vcb->MetadataBitmapFileInfo->Dloc->DataLoc.Mapping,
            Vcb->MetadataBitmapFileInfo->Dloc->DataLoc.Offset, NULL, NULL, NULL, NULL);
        if (descriptorLba == LBA_OUT_OF_EXTENT)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            goto done_metadata_bitmap;
        }
        Sbd->numOfBits = Vcb->MetadataBitCount;
        Sbd->numOfBytes = Vcb->MetadataBitmapByteCount;
        RtlCopyMemory(Sbd + 1, Vcb->MetadataBitmap, Vcb->MetadataBitmapByteCount);
        status = UDFMetadataBitmapStatus(Vcb,
            UDFOverlayDeletePrefreeMetadata(Vcb, (int8 *)(Sbd + 1), Vcb->MetadataBitCount));
        if (!NT_SUCCESS(status))
            goto done_metadata_bitmap;
        // FE/FID owners must be durable before allocation bits are published.
        status = UDFMetadataBitmapStatus(Vcb, UDFBarrierFlushDevice(Vcb->TargetDeviceObject));
        if (!NT_SUCCESS(status))
            goto done_metadata_bitmap;
        // ECMA 167 4/14.12: the CRC covers the two bitmap length fields only.
        UDFSetUpTag(Vcb, &Sbd->descTag, sizeof(SPACE_BITMAP_DESC),
                    UDFPhysLbaToPart(Vcb, Vcb->MetadataPhysRef, descriptorLba), 0);
        writeStarted = TRUE;
        status = UDFWriteFile__(IrpContext, Vcb, Vcb->MetadataBitmapFileInfo,
                               0, len, FALSE, (int8 *)Sbd, &written);
        status = UDFMetadataBitmapStatus(Vcb, UDFExactWriteStatus(status, written, len));
        // The bitmap may be embedded in its File Entry. Flush it before the LVID.
        if (NT_SUCCESS(status))
            status = UDFMetadataBitmapStatus(Vcb,
                UDFFlushFile__(IrpContext, Vcb, Vcb->MetadataBitmapFileInfo, 0));
        if (NT_SUCCESS(status))
            status = UDFMetadataBitmapStatus(Vcb, UDFBarrierFlushDevice(Vcb->TargetDeviceObject));
        if (NT_SUCCESS(status))
        {
            RtlZeroMemory(Vcb->MetadataPendingAlloc, Vcb->MetadataBitmapByteCount);
            Vcb->MetadataBitmapModified = FALSE;
        }

    done_metadata_bitmap:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        // A failed or torn bitmap write can no longer be treated as a clean
        // generation. Keep provenance and prevent subsequent writable flushes.
        if (writeStarted && (_SEH2_AbnormalTermination() || !NT_SUCCESS(status)))
            UDFCowFail(Vcb, _SEH2_AbnormalTermination() ? STATUS_IO_DEVICE_ERROR : status);
        if (Sbd)
            DbgFreePool(Sbd);
        UDFReleaseResource(&(Vcb->BitMapResource1));
    }
    _SEH2_END;
    return status;
}

/*
    Reads Extended Attributes
    Caller should use UDFGetFileEALength to allocate Buffer of sufficient
    size
 *//*
NTSTATUS
UDFReadFileEA(
    IN PVCB Vcb,
    IN PDIR_INDEX FileDirNdx,
    OUT int8* Buffer
    )
{
    PFILE_ENTRY FileEntry;
    NTSTATUS status;

    if (FileDirNdx->FileInfo) {
        FileEntry = (PFILE_ENTRY)(FileDirNdx->FileInfo->Dloc->FileEntry);
    } else {
        FileEntry = (PFILE_ENTRY)MyAllocatePool__(NonPagedPool, Vcb->BlockSize);
        if (!FileEntry) return;
        if (!NT_SUCCESS(status = UDFReadFileEntry(
                Vcb, &(FileDirNdx->FileEntry), FileEntry, &Ident))) {
            MyFreePool__(FileEntry);
            return status;
        }
    }
}*/
/*
    This dumb routine checks if the file has been found is deleted
    It is introduced to make main modules FS-type independent
 */
/*BOOLEAN
UDFIsDeleted(
    IN PDIR_INDEX DirNdx
    )
{
    return (DirNdx->FileCharacteristics & FILE_DELETED);
} */

/*BOOLEAN
UDFIsADirectory(
    IN PUDF_FILE_INFO FileInfo
    )
{
    ValidateFileInfo(FileInfo);

    if (!FileInfo) return FALSE;
    if (FileInfo->Dloc->DirIndex) return TRUE;
    if (!(FileInfo->FileIdent)) return FALSE;
    return (FileInfo->FileIdent->fileCharacteristics & FILE_DIRECTORY);
} */
/*
    This routine calculates actual allocation size
 */
/*int64
UDFGetFileAllocationSize(
    IN PVCB Vcb,
    IN PUDF_FILE_INFO FileInfo
    )
{
    ValidateFileInfo(FileInfo);

    return UDFGetExtentLength(FileInfo->Dloc->DataLoc.Mapping);// +
//           UDFGetExtentLength(FileInfo->Dloc->FELoc.Mapping) +
//           UDFGetExtentLength(FileInfo->Dloc->AllocLoc.Mapping) - Vcb->BlockSize;
}*/

/*
    This routine checks if the directory is empty
 */
BOOLEAN
UDFIsDirEmpty(IN PDIR_INDEX_HDR hCurDirNdx)
{
    uint32 fc;
    uint_di i;
    PDIR_INDEX_ITEM CurDirNdx;
    // not empty
    for (i = 2; (CurDirNdx = UDFDirIndex(hCurDirNdx, i)); i++)
    {
        fc = CurDirNdx->FileCharacteristics;
        if (!(fc & (FILE_PARENT | FILE_DELETED)) && CurDirNdx->Length)
            return FALSE;
    }
    return TRUE;
} // end UDFIsDirEmpty()

/*
    Calc logicalBlocksRecorded from recorded extents of mapping (zero for in ICB data)
*/
static void
UDFSetRecordedBlocks(IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo)
{
    uint64 Total = 0;
    uint16 AllocMode;
    PFILE_ENTRY FE = NULL;
    PEXTENDED_FILE_ENTRY EFE = NULL;
    PEXTENT_MAP Extent = NULL;

    FE = (PFILE_ENTRY)(FileInfo->Dloc->FileEntry);

    AllocMode = FE->icbTag.flags & ICB_FLAG_ALLOC_MASK;

    Extent = FileInfo->Dloc->DataLoc.Mapping;

    if (Extent && AllocMode != ICB_FLAG_AD_IN_ICB)
    {
        while (Extent->extLength)
        {
            Total += ((Extent->extLength >> 30) == EXTENT_RECORDED_ALLOCATED) *
                     (((Extent->extLength & UDF_EXTENT_LENGTH_MASK) + Vcb->SectorSize - 1) >>
                      Vcb->SectorShift);
            Extent++;
        }
    }

    if (FileInfo->Dloc->FileEntry->tagIdent == TID_FILE_ENTRY)
    {
        FE->logicalBlocksRecorded = Total;
    }
    else if (FileInfo->Dloc->FileEntry->tagIdent == TID_EXTENDED_FILE_ENTRY)
    {
        EFE = (PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry);
        EFE->logicalBlocksRecorded = Total;
    }
}

static BOOLEAN
UDFAllocDescsStartInFEBlock(IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo)
{
    uint16 AllocMode;

    AllocMode = ((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->icbTag.flags & ICB_FLAG_ALLOC_MASK;

    return (FileInfo->Dloc->AllocLoc.Mapping && AllocMode != ICB_FLAG_AD_IN_ICB) &&
           (FileInfo->Dloc->AllocLoc.Mapping[0].extLocation ==
            FileInfo->Dloc->FELoc.Mapping[0].extLocation) &&
           (FileInfo->Dloc->AllocLoc.Offset == FileInfo->Dloc->FileEntryLen) &&
           (FileInfo->Dloc->AllocLoc.Offset < Vcb->SectorSize);
}

static BOOLEAN
UDFAllocDescsInFEBlock(IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo)
{
    return UDFAllocDescsStartInFEBlock(Vcb, FileInfo) &&
           ((FileInfo->Dloc->AllocLoc.Offset + FileInfo->Dloc->AllocLoc.Length) <= Vcb->SectorSize);
}

static NTSTATUS
UDFSyncInIcbData(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo)
{
    uint32 FELen = FileInfo->Dloc->FileEntryLen;
    int8 *FEBuf = (int8 *)(FileInfo->Dloc->FileEntry);

    if (FELen + FileInfo->Dloc->DataLoc.Length > Vcb->SectorSize)
        return STATUS_FILE_CORRUPT_ERROR;

    RtlZeroMemory(FEBuf + FELen, Vcb->SectorSize - FELen);
    if (!FileInfo->Dloc->DataLoc.Length)
        return STATUS_SUCCESS;

    return UDFReadExtent(IrpContext,
                         Vcb,
                         &FileInfo->Dloc->DataLoc,
                         0,
                         (uint32)(FileInfo->Dloc->DataLoc.Length),
                         FALSE,
                         FEBuf + FELen);
}

static uint32
UDFSerializeFEBlock(IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo, IN uint32 PartNum)
{
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;

    uint32 FELen = Dloc->FileEntryLen;
    int8 *FEBuf = (int8 *)(Dloc->FileEntry);

    uint16 AllocMode;
    uint32 TailLen, WriteLen;
    int64 InfoLen;
    uint32 lba = Dloc->FELoc.Mapping[0].extLocation;

    UDFSetAllocDescLen(Vcb, FileInfo);
    UDFSetRecordedBlocks(Vcb, FileInfo);

    if (Dloc->FileEntry->tagIdent == TID_FILE_ENTRY)
        InfoLen = ((PFILE_ENTRY)(Dloc->FileEntry))->informationLength;
    else
        InfoLen = ((PEXTENDED_FILE_ENTRY)(Dloc->FileEntry))->informationLength;

    if (InfoLen != Dloc->DataLoc.Length)
        UDFSetFileSize(FileInfo, Dloc->DataLoc.Length);

    if (Dloc->FileEntry->tagIdent == TID_FILE_ENTRY)
        TailLen = ((PFILE_ENTRY)(Dloc->FileEntry))->lengthAllocDescs;
    else
        TailLen = ((PEXTENDED_FILE_ENTRY)(Dloc->FileEntry))->lengthAllocDescs;

    AllocMode = ((PFILE_ENTRY)(Dloc->FileEntry))->icbTag.flags & ICB_FLAG_ALLOC_MASK;

    if (((AllocMode == ICB_FLAG_AD_IN_ICB) || UDFAllocDescsStartInFEBlock(Vcb, FileInfo)) &&
        (FELen + TailLen <= Vcb->SectorSize))
    {
        RtlZeroMemory(FEBuf + FELen + TailLen, Vcb->SectorSize - FELen - TailLen);
        WriteLen = Vcb->SectorSize;
    }
    else
    {
        TailLen = 0;
        WriteLen = (uint32)(Dloc->FELoc.Length);
    }

    UDFSetUpTag(Vcb,
                Dloc->FileEntry,
                (uint16)(FELen + TailLen),
                UDFPhysLbaToPart(Vcb, PartNum, lba),
                0);
    UDFPrint(("Desc CRC Len %x\n", Dloc->FileEntry->descCRCLength));

    return WriteLen;
}

static NTSTATUS
UDFWriteFEBlock(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_FILE_INFO FileInfo, uint32 PartNum)
{
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;
    uint32 WriteLen;
    SIZE_T WrittenBytes = 0;
    NTSTATUS status = UDFFlushDirectoryAppend(IrpContext, Vcb, FileInfo);
    if (!NT_SUCCESS(status))
    {
        UDFRememberMetadataWritebackError(IrpContext, Vcb, FileInfo, status);
        return status;
    }
    WriteLen = UDFSerializeFEBlock(Vcb, FileInfo, PartNum);
    /* A failed or short write may have replaced part of the old sector.
     * It must never leave an eligible old attribute-only checkpoint. */
    UDFDirectoryFEWriteStarting(Dloc);
    status = UDFWriteExtent(IrpContext,
                            Vcb,
                            &Dloc->FELoc,
                            0,
                            WriteLen,
                            FALSE,
                            (int8 *)Dloc->FileEntry,
                            &WrittenBytes);
    status = UDFExactWriteStatus(status, WrittenBytes, WriteLen);
    if (NT_SUCCESS(status))
    {
        /* File data copy-on-write: blocks the written mapping dropped. */
        if (Dloc->CowDataFrees)
        {
            UDFCowDataFeWritten(Vcb, Dloc);
            /* The FE transfer completed but allocation retirement failed.
             * Do not authorize a clean metadata commit or FE relocation
             * retry; the original failure remains latched on the VCB. */
            if (!NT_SUCCESS(UDFCowFailureStatus(Vcb)))
            {
                status = STATUS_IO_DEVICE_ERROR;
                UDFRememberMetadataWritebackError(IrpContext, Vcb, FileInfo, status);
                return status;
            }
        }
        /* The physical transfer succeeded, but cache-owner retirement has
         * not yet been confirmed. Do not reuse an older committed boundary. */
        Dloc->DirectoryCommitKnown = FALSE;
        status = UDFDirectoryAppendFECommitted(FileInfo);
        if (NT_SUCCESS(status))
        {
            Dloc->DirectoryCommittedLength = Dloc->DataLoc.Length;
            Dloc->DirectoryCommitKnown = TRUE;
            UDFDirectoryFEWriteCompleted(Vcb, FileInfo, WriteLen);
        }
        else
        {
            Dloc->DataLoc.Modified = TRUE;
            Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
        }
    }
    UDFRememberMetadataWritebackError(IrpContext, Vcb, FileInfo, status);
    return status;
}

static NTSTATUS
UDFWriteFileData(IN PIRP_CONTEXT IrpContext,
                 IN PVCB Vcb,
                 IN PUDF_FILE_INFO FileInfo,
                 IN int64 Offset,
                 IN SIZE_T Length,
                 IN BOOLEAN Direct,
                 IN int8 *Buffer,
                 OUT PSIZE_T WrittenBytes)
{
    NTSTATUS status;
    uint32 PartNum;
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;

    /* UDFWriteExtent accumulates bytes; this wrapper returns a fresh count. */
    if (!WrittenBytes)
        return STATUS_INVALID_PARAMETER;
    *WrittenBytes = 0;
    if ((Length && !Buffer) || Offset < 0 ||
        (uint64)Length > (uint64)(MAXLONGLONG - Offset))
        return STATUS_INVALID_PARAMETER;
    if (((((PFILE_ENTRY)(Dloc->FileEntry))->icbTag.flags & ICB_FLAG_ALLOC_MASK) !=
         ICB_FLAG_AD_IN_ICB) ||
        (Dloc->DataLoc.Offset != Dloc->FileEntryLen) ||
        (Offset + (int64)Length > Dloc->DataLoc.Length) ||
        ((PartNum = UDFGetRefPartNumByPhysLba(Vcb, Dloc->FELoc.Mapping[0].extLocation)) ==
         (uint32)-1))
    {
        status = UDFWriteExtent(IrpContext, Vcb, &Dloc->DataLoc, Offset,
                                Length, Direct, Buffer, WrittenBytes);
        return UDFExactWriteStatus(status, *WrittenBytes, Length);
    }

    /* New File Entries are zero-initialized, and an opened File Entry was
       read as a complete sector.  Every in-ICB write through this routine
       copies its bytes into that same sector-sized buffer before the full
       FE write.  Re-reading the on-disk in-ICB payload here only duplicates
       the buffered bytes on rewritable media.  Keep the read for sequential
       media, where the next writable location may change between writes. */
    if (Dloc->DataLoc.Length < 0 ||
        (uint64)Dloc->FileEntryLen + (uint64)Dloc->DataLoc.Length > Vcb->SectorSize ||
        (uint64)Offset > (uint64)Dloc->DataLoc.Length ||
        Length > (uint64)Dloc->DataLoc.Length - (uint64)Offset)
        return STATUS_FILE_CORRUPT_ERROR;
    if (Vcb->CDR_Mode)
    {
        status = UDFSyncInIcbData(IrpContext, Vcb, FileInfo);
        if (status == STATUS_PENDING)
            status = STATUS_IO_DEVICE_ERROR;
        if (!NT_SUCCESS(status))
            return status;
    }

    if (Length)
        RtlCopyMemory((int8 *)(Dloc->FileEntry) + Dloc->FileEntryLen + (uint32)Offset,
                      Buffer,
                      Length);

    if (UDFDeferNewFileMetadata(IrpContext, Vcb, FileInfo))
    {
        Dloc->DataLoc.Modified = TRUE;
        Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
        *WrittenBytes = Length;
        return STATUS_SUCCESS;
    }
    status = UDFWriteFEBlock(IrpContext, Vcb, FileInfo, PartNum);

    if (NT_SUCCESS(status))
    {
        *WrittenBytes = Length;

        /* UDFWriteFEBlock committed the entire in-ICB FE sector, including
           its data and allocation length.  On rewritable media an otherwise
           unchanged FE need not be written again at the next cleanup flush.
           Keep dirty state when allocation/relocation or directory retagging
           is still pending.  Sequential media has different write ordering. */
        if (Length && !Vcb->CDR_Mode && !Dloc->FELoc.Modified && !Dloc->AllocLoc.Modified &&
            !Dloc->AllocLoc.Mapping &&
            (!Dloc->DirIndex ||
             (!!(Dloc->DirIndex->DIFlags & UDF_DI_FLAG_INIT_IN_ICB) == !!Dloc->DataLoc.Offset)))
        {
            Dloc->DataLoc.Modified = FALSE;
            Dloc->FE_Flags &= ~UDF_FE_FLAG_FE_MODIFIED;
        }
    }

    return status;
}

/*
 */
static NTSTATUS
UDFFlushFEInternal(IN PIRP_CONTEXT IrpContext,
                   IN PVCB Vcb,
                   IN PUDF_FILE_INFO FileInfo,
                   IN uint32 PartNum,
                   int8 *StageBuffer,
                   PBOOLEAN Staged)
{
    int8 *NewAllocDescs = NULL;
    NTSTATUS status;
    SIZE_T WrittenBytes = 0;
    uint16 AllocMode;
    uint32 lba;

    AllocMode = ((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->icbTag.flags & ICB_FLAG_ALLOC_MASK;
#ifdef UDF_DBG
    /*    if (UDFIsADirectory(FileInfo) && (UDFGetFileSize(FileInfo) < 0x28) &&
       !UDFIsDeleted(UDFDirIndex(DirInfo->Dloc->DirIndex, FileInfo->Index)) ) {
        BrutePoint();
    }*/
    //    ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation);
    if (FileInfo->Dloc->FELoc.Offset)
    {
        BrutePoint();
    }
    if (FileInfo->Dloc->AllocLoc.Mapping)
    {
        ASSERT(AllocMode != ICB_FLAG_AD_IN_ICB);
    }
#endif // UDF_DBG
retry_flush_FE:
    /* Append payload and its recorded mapping must be committed before AD
     * serialization and before a longer directory FE becomes visible. */
    status = UDFFlushDirectoryAppend(IrpContext, Vcb, FileInfo);
    if (!NT_SUCCESS(status))
        return status;
    UDFPrint(("  FlushFE: %x\n", FileInfo->Dloc->FELoc.Mapping[0].extLocation));

    /* Retagging is meaningful only for directories.  It returns
     * STATUS_NOT_A_DIRECTORY for an ordinary file, and a real I/O failure
     * must stop this FE flush while its dirty state is still retained. */
    if (FileInfo->Dloc->DirIndex)
    {
        status = UDFReTagDirectory(IrpContext, Vcb, FileInfo);
        if (!NT_SUCCESS(status))
            return status;
    }
    if (FileInfo->Dloc->DataLoc.Modified || FileInfo->Dloc->AllocLoc.Modified)
    {
        /* Mapping generation these descriptors are built from (file data
         * copy-on-write releases replaced blocks against it). */
        LONG cowGen = FileInfo->Dloc->CowDataGen;
        ASSERT(PartNum != (uint32)(-1));
        // prepare new AllocDescs for flushing...
        NewAllocDescs = NULL;
        if (!NT_SUCCESS(status =
                            UDFBuildAllocDescs(IrpContext, Vcb, PartNum, FileInfo, &NewAllocDescs)))
        {
            UDFPrint(("  FlushFE: UDFBuildAllocDescs() faliled (%x)\n", status));
            if (NewAllocDescs)
                MyFreePool__(NewAllocDescs);
            return status;
        }
#ifdef UDF_DBG
        ASSERT(UDFGetFileSize(FileInfo) <= UDFGetExtentLength(FileInfo->Dloc->DataLoc.Mapping));
        AllocMode = ((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->icbTag.flags & ICB_FLAG_ALLOC_MASK;
#endif // UDF_DBG                                                                                  \
    // initiate update of lengthAllocDescs
        FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
        if (NewAllocDescs && UDFAllocDescsInFEBlock(Vcb, FileInfo))
        {
            int8 *feBuffer;

            feBuffer = (int8 *)FileInfo->Dloc->FileEntry;

            RtlCopyMemory(feBuffer + FileInfo->Dloc->AllocLoc.Offset,
                          NewAllocDescs,
                          (uint32)(FileInfo->Dloc->AllocLoc.Length));
            RtlZeroMemory(feBuffer + (FileInfo->Dloc->AllocLoc.Offset +
                                      (uint32)(FileInfo->Dloc->AllocLoc.Length)),
                          Vcb->SectorSize - (FileInfo->Dloc->AllocLoc.Offset +
                                             (uint32)(FileInfo->Dloc->AllocLoc.Length)));

            MyFreePool__(NewAllocDescs);
        }
        else if (NewAllocDescs)
        {
            ASSERT(AllocMode != ICB_FLAG_AD_IN_ICB);
            _SEH2_TRY
            {
                status = UDFPadLastSector(IrpContext, Vcb, &FileInfo->Dloc->AllocLoc);
                if (NT_SUCCESS(status))
                {
                    WrittenBytes = 0;
                    status = UDFWriteExtent(IrpContext, Vcb, &FileInfo->Dloc->AllocLoc, 0,
                                            (uint32)FileInfo->Dloc->AllocLoc.Length, FALSE,
                                            NewAllocDescs, &WrittenBytes);
                    status = UDFExactWriteStatus(status, WrittenBytes,
                                                 (SIZE_T)FileInfo->Dloc->AllocLoc.Length);
                    if (NT_SUCCESS(status) && UDFAllocDescsStartInFEBlock(Vcb, FileInfo))
                        RtlCopyMemory((int8 *)FileInfo->Dloc->FileEntry + FileInfo->Dloc->AllocLoc.Offset,
                                      NewAllocDescs, min((uint32)FileInfo->Dloc->AllocLoc.Length,
                                             Vcb->SectorSize - FileInfo->Dloc->AllocLoc.Offset));
                }
            }
            _SEH2_FINALLY
            {
                MyFreePool__(NewAllocDescs);
            }
            _SEH2_END;
            if (!NT_SUCCESS(status))
            {
                UDFPrint(("  FlushFE: UDFWriteExtent() faliled (%x)\n", status));
                return status;
            }
#ifdef UDF_DBG
        }
        else
        {
            ASSERT(AllocMode == ICB_FLAG_AD_IN_ICB);
#endif // UDF_DBG
        }
        FileInfo->Dloc->DataLoc.Modified = FALSE;
        FileInfo->Dloc->AllocLoc.Modified = FALSE;
        /* A relocation that raced with this rebuild keeps the entry dirty. */
        KeMemoryBarrier();
        if (FileInfo->Dloc->CowDataGen != cowGen)
            FileInfo->Dloc->DataLoc.Modified = TRUE;
        FileInfo->Dloc->CowDataGenBuilt = cowGen;
    }
    else
    {
#if defined(UDF_DBG) && !defined(UDF_CHECK_UTIL)
        if (FileInfo->Dloc->DataLoc.Mapping[0].extLength ==
                (uint32)(EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30) &&
            FileInfo->Dloc->DataLoc.Mapping[0].extLocation == 0)
        {
            // This case occurs when DeletePending is set for directories.
            // UDFUnlinkFile__ has been called.
            ASSERT(UDFGetExtentLength(FileInfo->Dloc->DataLoc.Mapping) == 0);
        }
        else
        {
            ASSERT(UDFGetFileSize(FileInfo) <= UDFGetExtentLength(FileInfo->Dloc->DataLoc.Mapping));
        }
#endif // UDF_DBG
    }
    /*
     * if (FileInfo->Fcb &&
     *     ((FileInfo->Dloc->FELoc.Mapping[0].extLocation > Vcb->SessionEndLba) ||
     *      (Vcb->BitmapFcb ?
     *       UDFIsBitmapBitFree(Vcb, FileInfo->Dloc->FELoc.Mapping[0].extLocation -
     *                          Vcb->Partitions[0].PartitionRoot) :
     *       UDFGetFreeBit(((uint32 *)(Vcb->FSBM_Bitmap)),
     *                     FileInfo->Dloc->FELoc.Mapping[0].extLocation -
     *                     Vcb->Partitions[0].PartitionRoot))))
     * {
     *     BrutePoint();
     * }
     */
    /*    if (FileInfo->Dloc->FELoc.Mapping[0].extLocation) {
        ASSERT( FileInfo->Dloc->FileEntry->tagLocation ==
               (FileInfo->Dloc->FELoc.Mapping[0].extLocation - 0x580));
    }*/
    if ((FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_FE_MODIFIED) || FileInfo->Dloc->FELoc.Modified)
    {
        ASSERT(PartNum != (uint32)(-1));
        // UDF 2.50 File Entries may live in the metadata partition, whose
        // partition map is distinct from the physical partition map.
        ASSERT(PartNum < Vcb->PartitionMaps);
        if (PartNum == (uint32)(-1) || PartNum == (uint32)(-2))
        {
            UDFPrint(("  bad PartNum: %d\n", PartNum));
        }
        // flush FileEntry

        // if FE is located in remapped block, place it to reliable space
        lba = FileInfo->Dloc->FELoc.Mapping[0].extLocation;
        status = UDFCheckBadBlockRange(Vcb, lba, 1);
        if (status == STATUS_DEVICE_DATA_ERROR)
        {
            AdPrint(("  bad block under FE @%x\n", lba));
            goto relocate_FE;
        }
        if (!NT_SUCCESS(status))
            return status;

        AdPrint(("  setup tag: @%x\n", lba));
        ASSERT(lba);
        UDFPrint(("FELoc.Length = %x\n", FileInfo->Dloc->FELoc.Length));

        AllocMode = ((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->icbTag.flags & ICB_FLAG_ALLOC_MASK;
        /* Rewritable-media in-ICB writes update the same sector-sized FE
           buffer before committing the full FE block.  A separate disk read
           during flush only reloads those bytes; keep it for sequential
           media, where the writable location can move. */
        if (AllocMode == ICB_FLAG_AD_IN_ICB && Vcb->CDR_Mode)
        {

            status = UDFSyncInIcbData(IrpContext, Vcb, FileInfo);

            if (!NT_SUCCESS(status))
            {
                UDFPrint(("  FlushFE: UDFSyncInIcbData failed with : %x\n", status));
                return status;
            }
        }
        if (StageBuffer && UDFCanStageFileEntry(Vcb, FileInfo) &&
            UDFSerializeFEBlock(Vcb, FileInfo, PartNum) == 512)
        {
            RtlCopyMemory(StageBuffer, FileInfo->Dloc->FileEntry, 512);
            *Staged = TRUE;
            return STATUS_SUCCESS;
        }
        status = UDFWriteFEBlock(IrpContext, Vcb, FileInfo, PartNum);
        if (!NT_SUCCESS(status))
        {
            UDFPrint(("  FlushFE: UDFWriteExtent(2) failed (%x)\n", status));
            if (status == STATUS_DEVICE_DATA_ERROR)
            {
            relocate_FE:
                UDFPrint(("  try to relocate\n"));

                EXTENT_INFO _FEExtInfo = {0};
                // calculate the length required

                // allocate block for FE
                if (NT_SUCCESS(UDFAllocateFESpace(IrpContext,
                                                  Vcb,
                                                  FileInfo->ParentFile,
                                                  PartNum,
                                                  &_FEExtInfo,
                                                  (uint32)(FileInfo->Dloc->FELoc.Length))))
                {
                    UDFPrint(("  relocate %x -> %x\n", lba, _FEExtInfo.Mapping[0].extLocation));

                    UDFMarkSpaceAsXXX(Vcb, 0, FileInfo->Dloc->FELoc.Mapping, AS_BAD);

                    status = UDFRelocateDloc(Vcb, FileInfo->Dloc,
                                             _FEExtInfo.Mapping[0].extLocation);
                    if (!NT_SUCCESS(status))
                    {
                        // The old region may already be marked bad. Keep
                        // the new reservation but do not publish its map.
                        UDFCowFail(Vcb, status);
                        MyFreePool__(_FEExtInfo.Mapping);
                        return status;
                    }
                    MyFreePool__(FileInfo->Dloc->FELoc.Mapping);
                    FileInfo->Dloc->FELoc.Mapping = _FEExtInfo.Mapping;

                    FileInfo->Dloc->FELoc.Modified = TRUE;
                    FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;

                    AllocMode = ((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->icbTag.flags &
                                ICB_FLAG_ALLOC_MASK;
                    if (AllocMode == ICB_FLAG_AD_IN_ICB)
                    {
                        UDFPrint(("  IN-ICB data lost\n"));
                        UDFCowDataHintInvalidate(FileInfo->Dloc);
                        FileInfo->Dloc->DataLoc.Mapping[0].extLocation =
                            _FEExtInfo.Mapping[0].extLocation;
                        FileInfo->Dloc->DataLoc.Modified = TRUE;
                    }
                    else
                    {
                        FileInfo->Dloc->AllocLoc.Mapping[0].extLocation =
                            _FEExtInfo.Mapping[0].extLocation;
                        FileInfo->Dloc->AllocLoc.Modified = TRUE;
                    }

                    if (FileInfo->Index >= 2)
                    {
                        PDIR_INDEX_ITEM DirNdx;
                        DirNdx = UDFDirIndex(UDFGetDirIndexByFileInfo(FileInfo), FileInfo->Index);
                        if (DirNdx)
                        {
                            UDFPrint(("  update reference in FI\n"));
                            DirNdx->FileEntryLoc.logicalBlockNum =
                                FileInfo->FileIdent->icb.extLocation.logicalBlockNum =
                                    UDFPhysLbaToPart(Vcb,
                                                     PartNum,
                                                     _FEExtInfo.Mapping[0].extLocation);
                            DirNdx->FI_Flags |= UDF_FI_FLAG_FI_MODIFIED;
                        }
                    }
                    // this will update
                    UDFPrint(("  retry flush...\n"));
                    goto retry_flush_FE;
                }
                if (_FEExtInfo.Mapping)
                    MyFreePool__(_FEExtInfo.Mapping);
            }
            BrutePoint();
            return status;
        }
        FileInfo->Dloc->FE_Flags &= ~UDF_FE_FLAG_FE_MODIFIED;
        FileInfo->Dloc->FELoc.Modified = FALSE;
    }
    else
    {
        ASSERT((FileInfo->Dloc->FileEntry->descVersion == 2) ||
               (FileInfo->Dloc->FileEntry->descVersion == 3));
    }
#ifdef UDF_DBG
    if (FileInfo->Dloc->AllocLoc.Mapping)
    {
        ASSERT(AllocMode != ICB_FLAG_AD_IN_ICB);
    }
    else
    {
        ASSERT(AllocMode == ICB_FLAG_AD_IN_ICB);
    }
#endif // UDF_DBG
    return STATUS_SUCCESS;
} // end UDFFlushFEInternal()

NTSTATUS
UDFFlushFE(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_FILE_INFO FileInfo, uint32 PartNum)
{
    PUDF_DATALOC_INFO dloc;
    NTSTATUS status = UDFDrainNewFileData(IrpContext, Vcb, FileInfo);

    if (NT_SUCCESS(status))
    {
        dloc = FileInfo->Dloc;
        /* A regular file with no pending metadata has nothing to publish.
         * Keep directories on the full path because they may need retagging. */
        if (!dloc->DirIndex && !dloc->DataLoc.Modified && !dloc->AllocLoc.Modified &&
            !dloc->FELoc.Modified &&
            !FlagOn(dloc->FE_Flags, UDF_FE_FLAG_FE_MODIFIED | UDF_FE_FLAG_NEW_UNPUBLISHED) &&
            !UDFDirectoryAppendPending(FileInfo))
            status = STATUS_SUCCESS;
        else
            status = UDFFlushFEInternal(IrpContext, Vcb, FileInfo, PartNum, NULL, NULL);
    }
    UDFRememberMetadataWritebackError(IrpContext, Vcb, FileInfo, status);
    return status;
}

NTSTATUS
UDFStageNewFileEntry(PIRP_CONTEXT IrpContext,
                     PVCB Vcb,
                     PUDF_FILE_INFO FileInfo,
                     uint32 PartNum,
                     int8 *Buffer,
                     PBOOLEAN Staged)
{
    *Staged = FALSE;
    return UDFFlushFEInternal(IrpContext, Vcb, FileInfo, PartNum, Buffer, Staged);
}

NTSTATUS
UDFFlushFI(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo, IN uint32 PartNum)
{
    PUDF_FILE_INFO DirInfo;
    PDIR_INDEX_ITEM DirNdx;
    NTSTATUS status;
    SIZE_T WrittenBytes = 0;
    uint32 lba;
    uint32 parentPart, tagLoc;

    //    ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation);
    // Some files have no FI.
    if (!FileInfo || !FileInfo->Dloc)
        return STATUS_FILE_CORRUPT_ERROR;
    DirInfo = FileInfo->ParentFile;
    if (!DirInfo || UDFIsAStreamDir(FileInfo))
        return STATUS_SUCCESS;
    if (!DirInfo->Dloc || !(DirNdx = UDFDirIndex(DirInfo->Dloc->DirIndex, FileInfo->Index)))
        return STATUS_FILE_CORRUPT_ERROR;
//    ASSERT(FileInfo->FileIdent->lengthFileIdent < 0x80);
#ifdef UDF_DBG
    if (FileInfo->FileIdent && (DirNdx->FileCharacteristics & FILE_DELETED))
    {
        ASSERT(FileInfo->FileIdent->fileCharacteristics & FILE_DELETED);
    }
#endif // UDF_DBG
    UDFPrint(("  FlushFI: offs %x\n", (ULONG)(DirNdx->Offset)));

    if ((DirNdx->FI_Flags & UDF_FI_FLAG_FI_MODIFIED))
    {
        /* Test the FID we are about to publish, not stale characteristics
         * in its prior buffer. Deleted entries do not publish an FE. */
        if (!FileInfo->FileIdent || FileInfo->FileIdentLen < sizeof(FILE_IDENT_DESC) ||
            FileInfo->FileIdentLen > 0xffff || FileInfo->FileIdentLen != DirNdx->Length ||
            FileInfo->FileIdent->descTag.tagIdent != TID_FILE_IDENT_DESC ||
            (uint32)sizeof(FILE_IDENT_DESC) + FileInfo->FileIdent->lengthOfImpUse +
                FileInfo->FileIdent->lengthFileIdent > FileInfo->FileIdentLen ||
            PartNum >= Vcb->PartitionMaps || !DirInfo->Dloc->FELoc.Mapping ||
            !DirInfo->Dloc->FELoc.Mapping[0].extLength ||
            !DirInfo->Dloc->FELoc.Mapping[0].extLocation ||
            DirInfo->Dloc->FELoc.Mapping[0].extLocation >= LBA_NOT_ALLOCATED)
            return STATUS_FILE_CORRUPT_ERROR;
        /* The child's FE may belong to a different partition. FID tags
         * describe the containing directory's own logical block address. */
        parentPart = UDFGetRefPartNumByPhysLba(Vcb, DirInfo->Dloc->FELoc.Mapping[0].extLocation);
        if (parentPart >= Vcb->PartitionMaps)
            return STATUS_FILE_CORRUPT_ERROR;
        if ((FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_NEW_UNPUBLISHED) &&
            !(DirNdx->FileCharacteristics & FILE_DELETED))
        {
            status = UDFFlushFE(IrpContext, Vcb, FileInfo, PartNum);
            if (status == STATUS_PENDING)
                status = STATUS_IO_DEVICE_ERROR;
            if (!NT_SUCCESS(status))
                return status;
        }
        // flush FileIdent
        ASSERT(PartNum != (uint32)(-1));
        FileInfo->FileIdent->fileCharacteristics = DirNdx->FileCharacteristics;
        lba = UDFExtentOffsetToLba(Vcb,
                                   DirInfo->Dloc->DataLoc.Mapping,
                                   DirNdx->Offset,
                                   NULL,
                                   NULL,
                                   NULL,
                                   NULL);
        AdPrint(("  FI lba %x\n", lba));
        // check if requested Offset is allocated
        if (lba == (uint32)LBA_OUT_OF_EXTENT)
        {
            // write 1 byte
            status = UDFWriteFile__(IrpContext, Vcb, DirInfo, DirNdx->Offset,
                                    1, FALSE, (int8 *)FileInfo->FileIdent, &WrittenBytes);
            status = UDFExactWriteStatus(status, WrittenBytes, 1);
            if (!NT_SUCCESS(status))
            {
                BrutePoint();
                return status;
            }
            lba = UDFExtentOffsetToLba(Vcb,
                                       DirInfo->Dloc->DataLoc.Mapping,
                                       DirNdx->Offset,
                                       NULL,
                                       NULL,
                                       NULL,
                                       NULL);
            AdPrint(("  allocated FI lba %x\n", lba));
            // check if requested Offset is allocated
            if (lba == (uint32)LBA_OUT_OF_EXTENT)
            {
                BrutePoint();
                return STATUS_UNSUCCESSFUL;
            }
        }
        if (!lba || lba >= LBA_NOT_ALLOCATED ||
            (tagLoc = UDFPhysLbaToPart(Vcb, parentPart, lba)) >= LBA_NOT_ALLOCATED)
            return STATUS_FILE_CORRUPT_ERROR;
        // init structure
        UDFSetUpTag(Vcb,
                    &(FileInfo->FileIdent->descTag),
                    (uint16)(FileInfo->FileIdentLen),
                    tagLoc,
                    0);
        // record data
        {
            BOOLEAN publish = (FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_NEW_UNPUBLISHED) &&
                              !(FileInfo->FileIdent->fileCharacteristics & FILE_DELETED) &&
                              (FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_METADATA_WRITER) ||
                               IrpContext->MajorFunction == IRP_MJ_FLUSH_BUFFERS);
            BOOLEAN previous = FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_METADATA_PUBLISH) != 0;
            if (publish)
                SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_METADATA_PUBLISH);
            WrittenBytes = 0;
            _SEH2_TRY
            {
                status = UDFWriteFile__(IrpContext,
                                        Vcb,
                                        DirInfo,
                                        DirNdx->Offset,
                                        FileInfo->FileIdentLen,
                                        FALSE,
                                        (int8 *)FileInfo->FileIdent,
                                        &WrittenBytes);
            }
            _SEH2_FINALLY
            {
                if (!previous)
                    ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_METADATA_PUBLISH);
                if (_SEH2_AbnormalTermination())
                    UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
            }
            _SEH2_END;
            if (status == STATUS_PENDING || (NT_SUCCESS(status) && WrittenBytes != FileInfo->FileIdentLen))
                UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
            else if (!NT_SUCCESS(status) && WrittenBytes)
                UDFCowFail(Vcb, status);
            status = UDFExactWriteStatus(status, WrittenBytes, FileInfo->FileIdentLen);
            if (!NT_SUCCESS(status))
                return status;
            if (!(FileInfo->FileIdent->fileCharacteristics & FILE_DELETED))
            {
                if (FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_NEW_UNPUBLISHED)
                {
                    UDF_METADATA_COUNT(Vcb, 31);
#ifdef UDF_METADATA_BATCH_DIAGNOSTICS
                    if (IrpContext->MajorFunction == IRP_MJ_CREATE)
                        UDF_METADATA_COUNT(Vcb, 32);
                    else if (IrpContext->MajorFunction == IRP_MJ_CLEANUP)
                        UDF_METADATA_COUNT(Vcb, 33);
                    else if (IrpContext->MajorFunction == IRP_MJ_CLOSE)
                        UDF_METADATA_COUNT(Vcb, 34);
                    else
                        UDF_METADATA_COUNT(Vcb, 35);
#endif
                }
                FileInfo->Dloc->FE_Flags &= ~UDF_FE_FLAG_NEW_UNPUBLISHED;
            }
        }
        DirNdx->FI_Flags &= ~UDF_FI_FLAG_FI_MODIFIED;
    }

    return STATUS_SUCCESS;
} // end UDFFlushFI()

/*
    This routine updates AllocDesc sequence, FileIdent & FileEntry
    for given file
 */
static NTSTATUS
UDFFlushFile__Internal(IN PIRP_CONTEXT IrpContext,
                       IN PVCB Vcb,
                       IN PUDF_FILE_INFO FileInfo,
                       IN ULONG FlushFlags)
{
    ValidateFileInfo(FileInfo);

    if (!FileInfo)
        return STATUS_SUCCESS;
    NTSTATUS status;
    uint32 PartNum;

    status = UDFFlushDirectoryAppend(IrpContext, Vcb, FileInfo);
    if (!NT_SUCCESS(status))
        return status;
    ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation);
    PartNum = UDFGetRefPartNumByPhysLba(Vcb, FileInfo->Dloc->FELoc.Mapping[0].extLocation);
    if (PartNum == (uint32)-1)
    {
        UDFPrint(("  Is DELETED ?\n"));
        if (FileInfo->ParentFile)
        {
            PartNum =
                UDFGetRefPartNumByPhysLba(Vcb,
                                          FileInfo->ParentFile->Dloc->FELoc.Mapping[0].extLocation);
        }
        else
        {
            BrutePoint();
        }
    }
#ifdef UDF_CHECK_DISK_ALLOCATION
    if (FileInfo->Fcb &&
        (Vcb->BitmapFcb ? UDFIsBitmapBitFree(Vcb,
                                             FileInfo->Dloc->FELoc.Mapping[0].extLocation -
                                                 Vcb->Partitions[0].PartitionRoot)
                        : UDFGetFreeBit(((uint32 *)(Vcb->FSBM_Bitmap)),
                                        FileInfo->Dloc->FELoc.Mapping[0].extLocation -
                                            Vcb->Partitions[0].PartitionRoot)))
    {

        if (UDFIsAStreamDir(FileInfo))
        {
            if (!UDFIsSDirDeleted(FileInfo))
            {
                UDFPrint(("  Not DELETED SDir\n"));
                BrutePoint();
            }
            ASSERT(!FileInfo->Dloc->FELoc.Modified);
        }
        else if (!FileInfo->FileIdent || !(FileInfo->FileIdent->fileCharacteristics & FILE_DELETED))
        {
            if (!FileInfo->FileIdent)
                AdPrint(("  No FileIdent\n"));
            if (FileInfo->FileIdent && !(FileInfo->FileIdent->fileCharacteristics & FILE_DELETED))
                AdPrint(("  Not DELETED\n"));
            AdPrint(
                ("Flushing to Discarded block %x\n", FileInfo->Dloc->FELoc.Mapping[0].extLocation));
            BrutePoint();
        }
    }
#endif // UDF_CHECK_DISK_ALLOCATION

    // flush FE and pre-allocation charge for directories
    if (FileInfo->Dloc && FileInfo->Dloc->DirIndex)
    {
        // if Lite Flush is used, keep preallocations
        if (!(FlushFlags & UDF_FLUSH_FLAGS_LITE))
        {
            if (FileInfo->Dloc->DataLoc.Flags & EXTENT_FLAG_PREALLOCATED)
            {
                FileInfo->Dloc->DataLoc.Flags |= EXTENT_FLAG_CUT_PREALLOCATED;
                UDFCowDataHintInvalidate(FileInfo->Dloc);
                status = UDFResizeExtent(IrpContext,
                                         Vcb,
                                         PartNum,
                                         UDFGetFileSize(FileInfo),
                                         FALSE,
                                         &(FileInfo->Dloc->DataLoc));
                FileInfo->Dloc->DataLoc.Flags &= ~EXTENT_FLAG_CUT_PREALLOCATED;
                if (!NT_SUCCESS(status))
                    return status;
                FileInfo->Dloc->DataLoc.Flags &= ~EXTENT_FLAG_PREALLOCATED;
                AdPrint(("Dir pre-alloc truncated (Flush)\n"));
                FileInfo->Dloc->DataLoc.Modified = TRUE;
            }
        }
    }
    // flush FE
    if (!NT_SUCCESS(status = UDFFlushFE(IrpContext, Vcb, FileInfo, PartNum)))
    {
        UDFPrint(("Error flushing FE\n"));
        /* Keep the FE and its FID dirty for a later flush.  The write
         * failure does not authorize deleting the file's directory entry. */
        return status;
    }
    if (!NT_SUCCESS(status = UDFFlushFI(IrpContext, Vcb, FileInfo, PartNum)))
        return status;

    ASSERT((FileInfo->Dloc->FileEntry->descVersion == 2) ||
           (FileInfo->Dloc->FileEntry->descVersion == 3));

    return STATUS_SUCCESS;
} // end UDFFlushFile__Internal()

NTSTATUS
UDFFlushFile__(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_FILE_INFO FileInfo, ULONG FlushFlags)
{
    NTSTATUS status = UDFFlushFile__Internal(IrpContext, Vcb, FileInfo, FlushFlags);
    UDFRememberMetadataWritebackError(IrpContext, Vcb, FileInfo, status);
    return status;
}

/*
    This routine compares 2 FileInfo structures
 */
BOOLEAN
UDFCompareFileInfo(IN PUDF_FILE_INFO f1, IN PUDF_FILE_INFO f2)
{
    uint_di i;
    PDIR_INDEX_HDR hDirIndex1;
    PDIR_INDEX_HDR hDirIndex2;
    PDIR_INDEX_ITEM DirIndex1;
    PDIR_INDEX_ITEM DirIndex2;

    if (!f1 || !f2)
        return FALSE;
    if (f1->Dloc->FileEntryLen != f2->Dloc->FileEntryLen)
        return FALSE;
    //    if (f1->FileIdentLen != f2->FileIdentLen) return FALSE;
    /*    if (f1->Dloc->DirIndex && !f2->Dloc->DirIndex) return FALSE;
    if (f2->Dloc->DirIndex && !f1->Dloc->DirIndex) return FALSE;
    if ((f1->Dloc->DirIndex) &&
       (f1->Dloc->DirIndex->LastFrameCount != f2->Dloc->DirIndex->LastFrameCount)) return FALSE;*/
    if (f1->Index != f2->Index)
        return FALSE;
    if (!(f1->Dloc->DataLoc.Mapping))
        return FALSE;
    if (!(f2->Dloc->DataLoc.Mapping))
        return FALSE;
    if (f1->Dloc->DataLoc.Mapping[0].extLocation != f2->Dloc->DataLoc.Mapping[0].extLocation)
        return FALSE;
    if (f1->Dloc->DataLoc.Mapping[0].extLength != f2->Dloc->DataLoc.Mapping[0].extLength)
        return FALSE;
    //    if (f1-> != f2->) return FALSE;
    //    if (f1-> != f2->) return FALSE;
    //    if (f1-> != f2->) return FALSE;
    if (!(f1->Dloc->FileEntry))
        return FALSE;
    if (!(f2->Dloc->FileEntry))
        return FALSE;
    if (RtlCompareMemory(f1->Dloc->FileEntry, f2->Dloc->FileEntry, f2->Dloc->FileEntryLen) !=
        f2->Dloc->FileEntryLen)
        return FALSE;
    if (!(hDirIndex1 = f1->Dloc->DirIndex))
        return FALSE;
    if (!(hDirIndex2 = f2->Dloc->DirIndex))
        return FALSE;

    for (i = 2;
         (DirIndex1 = UDFDirIndex(hDirIndex1, i)) && (DirIndex2 = UDFDirIndex(hDirIndex2, i));
         i++)
    {
        if (DirIndex1->FName.Buffer && !DirIndex2->FName.Buffer)
            return FALSE;
        if (DirIndex2->FName.Buffer && !DirIndex1->FName.Buffer)
            return FALSE;
        if (!DirIndex2->FName.Buffer && !DirIndex1->FName.Buffer)
            continue;
        if (RtlCompareUnicodeString(&(DirIndex1->FName), &(DirIndex2->FName), FALSE))
        {
            return FALSE;
        }
        //        if (DirIndex1[i].FileEntry != DirIndex2[i].FileEntry)
        //            return FALSE;
        if (RtlCompareMemory(&(DirIndex1->FileEntryLoc),
                             &(DirIndex2->FileEntryLoc),
                             sizeof(lb_addr)) != sizeof(lb_addr))
            return FALSE;
    }

    return TRUE;
} // end UDFCompareFileInfo()

/*
    This routine computes 32-bit hash based on CRC-32 from SSH
 */
uint32 __fastcall crc32(IN uint8 *s, IN uint32 len)
{
    uint32 i;
    uint32 crc32val = 0;

    for (i = 0; i < len; i++, s++)
    {
        crc32val = crc32_tab[(crc32val ^ (*s)) & 0xff] ^ (crc32val >> 8);
    }
    return crc32val;
} // end crc32()

/*
    Calculate a 16-bit CRC checksum using ITU-T V.41 polynomial.

    The OSTA-UDF(tm) 1.50 standard states that using CRCs is mandatory.
    The polynomial used is: x^16 + x^12 + x^15 + 1
*/
uint16 __fastcall UDFCrc(IN uint8 *Data, IN SIZE_T Size, IN uint16 Crc)
{
    while (Size >= 4)
    {
        Crc = CrcTable4[0][((Crc >> 8) ^ Data[0]) & 0xff] ^
              CrcTable4[1][((Crc & 0xff) ^ Data[1]) & 0xff] ^
              CrcTable4[2][Data[2]] ^
              CrcTable[Data[3]];
        Data += 4;
        Size -= 4;
    }

    while (Size--)
        Crc = CrcTable[(Crc >> 8 ^ *Data++) & 0xff] ^ (Crc << 8);
    return Crc;
} // end UDFCrc()

/*
    Read the first block of a tagged descriptor & check it.
*/
BOOLEAN
UDFTaggedSectorValid(IN PVCB Vcb, IN const int8 *Buf, IN uint32 Location)
{
    const tag *Tag = (const tag *)Buf;
    const uint8 *Bytes = (const uint8 *)Buf;
    uint8 Checksum = 0;
    uint32 i;

    if (Vcb->SectorSize < sizeof(tag) || Tag->tagLocation != Location ||
        (Tag->descVersion != 2 && Tag->descVersion != 3) ||
        Tag->descCRCLength > Vcb->SectorSize - sizeof(tag))
        return FALSE;

    for (i = 0; i < sizeof(tag); i++)
    {
        if (i != 4)
            Checksum += Bytes[i];
    }
    if (Checksum != Tag->tagChecksum)
        return FALSE;

    return !Tag->descCRC ||
           Tag->descCRC == UDFCrc((uint8 *)Bytes + sizeof(tag), Tag->descCRCLength, 0);
}

NTSTATUS
UDFReadTagged(IN PIRP_CONTEXT IrpContext,
              PVCB Vcb,
              int8 *Buf,
              uint32 Block,
              uint32 Location,
              uint16 *Ident)
{
    NTSTATUS RC;
    tag *PTag = (tag *)Buf;
    //    icbtag* Icb = (icbtag*)(Buf+1);
    uint8 checksum;
    unsigned int i;
    int8 *tb;
    uint32 MetadataLbn, MirrorLba, MirrorFlags;
    int8 *MirrorBuf;
    NTSTATUS MirrorStatus;

    // Read the block
    if (Block == 0xFFFFFFFF)
        return 0;

    _SEH2_TRY
    {
        RC = UDFReadSectors(IrpContext, Vcb, FALSE, Block, 1, FALSE, Buf);
        if (!NT_SUCCESS(RC))
        {
            UDFPrint(("UDF: Block=%x, Location=%x: read failed\n", Block, Location));
            try_return(RC);
        }

        // A duplicated UDF 2.50 metadata partition is a recovery copy, not
        // merely reserved space.  On a bad primary descriptor, validate the
        // corresponding mirror sector before exposing it to the caller.
        if ((Vcb->MetadataFlags & UDF_METADATA_DUPLICATED) && Vcb->MetadataFileInfo &&
            Vcb->MetadataMirrorFileInfo && Vcb->MetadataMirrorFileInfo->Dloc &&
            Vcb->MetadataMirrorFileInfo->Dloc->DataLoc.Mapping &&
            !UDFTaggedSectorValid(Vcb, Buf, Location))
        {
            MetadataLbn = UDFPhysLbaToMetadata(Vcb, Block);
            if (MetadataLbn != LBA_OUT_OF_EXTENT)
            {
                MirrorLba = UDFExtentOffsetToLba(Vcb,
                                                 Vcb->MetadataMirrorFileInfo->Dloc->DataLoc.Mapping,
                                                 ((int64)MetadataLbn) << Vcb->SectorShift,
                                                 NULL,
                                                 NULL,
                                                 &MirrorFlags,
                                                 NULL);
                if (MirrorLba != LBA_OUT_OF_EXTENT && MirrorLba != Block &&
                    MirrorFlags == EXTENT_RECORDED_ALLOCATED)
                {
                    MirrorBuf = (int8 *)DbgAllocatePool(NonPagedPool, Vcb->SectorSize);
                    if (MirrorBuf)
                    {
                        MirrorStatus =
                            UDFReadSectors(IrpContext, Vcb, FALSE, MirrorLba, 1, FALSE, MirrorBuf);
                        if (NT_SUCCESS(MirrorStatus) &&
                            UDFTaggedSectorValid(Vcb, MirrorBuf, Location))
                        {
                            RtlCopyMemory(Buf, MirrorBuf, Vcb->SectorSize);
                            UDFPrint(("UDF: recovered metadata descriptor %x "
                                      "from mirror %x\n",
                                      Block,
                                      MirrorLba));
                        }
                        DbgFreePool(MirrorBuf);
                    }
                }
            }
        }

        *Ident = PTag->tagIdent;

        if (Location != PTag->tagLocation)
        {
            UDFPrint(("UDF: location mismatch block %x, tag %x != %x\n",
                      Block,
                      PTag->tagLocation,
                      Location));
            try_return(RC = STATUS_FILE_CORRUPT_ERROR);
        }

        /* Verify the tag checksum */
        checksum = 0;
        tb = Buf;
        for (i = 0; i < sizeof(tag); i++, tb++)
            checksum += (uint8)((i != 4) ? (*tb) : 0);

        if (checksum != PTag->tagChecksum)
        {
            UDFPrint(("UDF: tag checksum failed block %x\n", Block));
            try_return(RC = STATUS_CRC_ERROR);
        }

        // Verify the tag version
        if ((PTag->descVersion != 2) && (PTag->descVersion != 3))
        {
            UDFPrint(("UDF: Tag version 0x%04x != 0x0002 || 0x0003 block %x\n",
                      (PTag->descVersion),
                      Block));
            try_return(RC = STATUS_FILE_CORRUPT_ERROR);
        }

        // Verify the descriptor CRC
        if (((PTag->descCRCLength) + sizeof(tag) <= Vcb->SectorSize) &&
            (((PTag->descCRC) == UDFCrc((uint8 *)Buf + sizeof(tag), PTag->descCRCLength, 0)) ||
             !(PTag->descCRC)))
        {
            /*        UDFPrint(("Tag ID: %x, ver %x\t", PTag->tagIdent, PTag->descVersion ));
                    if ((i == TID_FILE_ENTRY) ||
                       (i == TID_EXTENDED_FILE_ENTRY)) {
                        UDFPrint(("StrategType: %x, ", Icb->strategyType ));
                        UDFPrint(("FileType: %x\t", Icb->fileType ));
                    }
                    UDFPrint(("\n"));*/
            try_return(RC = STATUS_SUCCESS);
        }
        UDFPrint(("UDF: Crc failure block %x: crc = %x, crclen = %x\n",
                  Block,
                  PTag->descCRC,
                  PTag->descCRCLength));
        RC = STATUS_CRC_ERROR;

    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        ;
    }
    _SEH2_END

    return RC;
} // end UDFReadTagged()

/* A created hard-link placeholder owns an empty in-ICB FE and exactly
 * one open reference. Transfer that reference and the FI ring atomically
 * with cached-open admission. Namespace resources protect raw FI pointers;
 * this lock is never held across FE/FID writes or allocation release. */
static NTSTATUS
UDFTransferHardLinkOwner(PVCB Vcb, PUDF_FILE_INFO Source, PUDF_FILE_INFO Target,
                         PDIR_INDEX_ITEM SourceIndex, PDIR_INDEX_ITEM TargetIndex,
                         ULONGLONG UniqueId, PUDF_DATALOC_INFO *Retired)
{
    PUDF_DATALOC_INFO Old, Shared;
    NTSTATUS status = STATUS_FILE_CORRUPT_ERROR;

    *Retired = NULL;
    UDFAcquireResourceExclusive(&Vcb->DlocResource, TRUE);
    _SEH2_TRY
    {
        Old = Target->Dloc;
        Shared = Source->Dloc;
        if (!Old || !Shared || Old == Shared || !SourceIndex || !TargetIndex ||
            SourceIndex == TargetIndex || TargetIndex->FileInfo != Target ||
            !Source->FileIdent || !Target->FileIdent || Source->FileIdent == Target->FileIdent ||
            Source->FileIdentLen < sizeof(FILE_IDENT_DESC) ||
            Target->FileIdentLen < sizeof(FILE_IDENT_DESC) ||
            (SourceIndex->FileCharacteristics & FILE_DELETED) ||
            (Source->FileIdent->fileCharacteristics & FILE_DELETED) ||
            !Shared->FileEntry || !Old->FileEntry || !Source->RefCount ||
            !Shared->FELoc.Mapping || !Shared->FELoc.Mapping[0].extLocation ||
            Target->RefCount != 1 || Target->OpenCount || Target->Fcb ||
            Old->CommonFcb || Old->LinkRefCount != 1 || Old->LinkedFileInfo != Target ||
            Target->NextLinkedFile != Target || Target->PrevLinkedFile != Target ||
            !Source->NextLinkedFile || !Source->PrevLinkedFile || !Shared->LinkedFileInfo ||
            Shared->LinkedFileInfo->Dloc != Shared ||
            Source->NextLinkedFile->PrevLinkedFile != Source ||
            Source->PrevLinkedFile->NextLinkedFile != Source ||
            Source->NextLinkedFile->Dloc != Shared || Source->PrevLinkedFile->Dloc != Shared ||
            !Shared->LinkRefCount || Shared->LinkRefCount >= MAXLONG ||
            (Old->FE_Flags & ~(UDF_FE_FLAG_FE_MODIFIED)) ||
            (Shared->FE_Flags & (UDF_FE_FLAG_RETIRING | UDF_FE_FLAG_UNDER_INIT |
                                 UDF_FE_FLAG_FREE_DEFERRED | UDF_FE_FLAG_NEW_UNPUBLISHED)) ||
            Old->DirIndex || Old->SDirInfo || Old->DirectoryAppend || Old->DirectoryFECheckpoint ||
            Old->DeletePrefree || Old->CowDataPrivate || Old->CowDataFrees ||
            Old->AllocLoc.Mapping || Old->DataLoc.Length || !Old->DataLoc.Mapping ||
            !Old->FELoc.Mapping || Old->DataLoc.Mapping == Old->FELoc.Mapping ||
            !Old->FELoc.Mapping[0].extLocation ||
            Old->FELoc.Mapping[0].extLocation == Shared->FELoc.Mapping[0].extLocation ||
            Old->DataLoc.Mapping[0].extLocation != Old->FELoc.Mapping[0].extLocation ||
            Old->FELoc.Mapping[0].extLength != Vcb->SectorSize || Old->FELoc.Mapping[1].extLength ||
            Old->DataLoc.Mapping[0].extLength != Vcb->SectorSize || Old->DataLoc.Mapping[1].extLength ||
            !Old->CacheIndex || Old->CacheIndex > Vcb->DlocCount || !Vcb->DlocList ||
            Vcb->DlocList[Old->CacheIndex - 1].Dloc != Old ||
            !Vcb->DlocLbaIndex || Vcb->DlocLbaCount > Vcb->DlocCount ||
            UDFFindDloc(Vcb, Old->FELoc.Mapping[0].extLocation) != (LONG)(Old->CacheIndex - 1) ||
            UDFGetFileLinkCount(Target) != 1 || UDFGetFileLinkCount(Source) < 1 ||
            UDFGetFileLinkCount(Source) >= UDF_MAX_LINK_COUNT)
            try_return(status);

        /* Keep the old cache key reserved until the new FID is written.
         * The placeholder has no other FI or FCB owner. */
        Old->FE_Flags |= UDF_FE_FLAG_RETIRING;
        Old->LinkedFileInfo = NULL;
        Old->LinkRefCount = 0;
        *Retired = Old;
        Target->Dloc = Shared;
        UDFInsertLinkedFile(Target, Source);
        InterlockedIncrement((PLONG)&Shared->LinkRefCount);

        Target->FileIdent->icb = Source->FileIdent->icb;
        Target->FileIdent->fileCharacteristics = Source->FileIdent->fileCharacteristics & ~FILE_DELETED;
        Target->FileIdent->fileVersionNum = Source->FileIdent->fileVersionNum;
        ((struct FidADImpUse *)&Target->FileIdent->icb.impUse)->uniqueID = (uint32)UniqueId;
        TargetIndex->FileCharacteristics = SourceIndex->FileCharacteristics & ~FILE_DELETED;
        TargetIndex->FileEntryLoc = SourceIndex->FileEntryLoc;
        /* Name/short-name flags belong to the target FID, not the source. */
        TargetIndex->FI_Flags = (TargetIndex->FI_Flags & ~UDF_FI_FLAG_SYS_ATTR) |
                                UDF_FI_FLAG_FI_MODIFIED | UDF_FI_FLAG_LINKED;
        SourceIndex->FI_Flags = (SourceIndex->FI_Flags & ~UDF_FI_FLAG_SYS_ATTR) | UDF_FI_FLAG_LINKED;
        UDFIncFileLinkCount(Source);
        status = STATUS_SUCCESS;
    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        UDFReleaseResource(&Vcb->DlocResource);
    }
    _SEH2_END;
    return status;
}

/* The new name has been written before the temporary FE is made reusable.
 * Snapshot its independently allocated buffers before removing the Dloc. */
static NTSTATUS
UDFReleaseHardLinkPlaceholder(PVCB Vcb, PUDF_DATALOC_INFO Old)
{
    EXTENT_INFO Fe = Old->FELoc;
    PEXTENT_MAP Data = Old->DataLoc.Mapping;
    tag *Entry = Old->FileEntry;
    NTSTATUS status = UDFDeleteSyncStatus(UDFRemoveDloc(Vcb, Old));
    if (!NT_SUCCESS(status))
        return status;
    _SEH2_TRY
    {
        status = UDFDeleteSyncStatus(UDFVolumeWriteFailureStatus(Vcb));
        if (NT_SUCCESS(status))
        {
            UDFFreeFESpace(Vcb, NULL, &Fe);
            status = UDFDeleteSyncStatus(UDFVolumeWriteFailureStatus(Vcb));
        }
    }
    _SEH2_FINALLY
    {
        MyFreePool__(Data);
        MyFreePool__(Fe.Mapping);
        MyFreePool__(Entry);
    }
    _SEH2_END;
    return status;
}

static NTSTATUS
UDFCommitHardLink(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_FILE_INFO Source,
                  PUDF_FILE_INFO Target, PUDF_FILE_INFO Parent,
                  PDIR_INDEX_ITEM SourceIndex, PDIR_INDEX_ITEM TargetIndex, ULONGLONG UniqueId)
{
    PUDF_DATALOC_INFO Old;
    NTSTATUS status = STATUS_IO_DEVICE_ERROR;
    BOOLEAN Complete = FALSE;
    _SEH2_TRY
    {
        status = UDFTransferHardLinkOwner(Vcb, Source, Target, SourceIndex, TargetIndex,
                                          UniqueId, &Old);
        if (!NT_SUCCESS(status))
            try_return(status);
        /* Flush the shared FE before the new FID, even if other links are
         * open. Close alone would skip the FE in that case. */
        status = UDFDeleteSyncStatus(UDFFlushFile__(IrpContext, Vcb, Target, 0));
        if (!NT_SUCCESS(status))
            try_return(status);
        /* FE relocation while writing the shared FE requires updating all
         * names; never report a successful link with mismatched ICBs. */
        if (Source->FileIdent->icb.extLocation.logicalBlockNum !=
                Target->FileIdent->icb.extLocation.logicalBlockNum ||
            Source->FileIdent->icb.extLocation.partitionReferenceNum !=
                Target->FileIdent->icb.extLocation.partitionReferenceNum)
            try_return(status = STATUS_FILE_CORRUPT_ERROR);
        status = UDFDeleteSyncStatus(UDFFlushFile__(IrpContext, Vcb, Parent, UDF_FLUSH_FLAGS_LITE));
        if (!NT_SUCCESS(status))
            try_return(status);
        status = UDFDeleteSyncStatus(UDFVolumeWriteFailureStatus(Vcb));
        if (!NT_SUCCESS(status))
            try_return(status);
        status = UDFReleaseHardLinkPlaceholder(Vcb, Old);
        if (!NT_SUCCESS(status))
            try_return(status);
        status = UDFDeleteSyncStatus(UDFCloseFile__(IrpContext, Vcb, Target));
        if (!NT_SUCCESS(status))
            try_return(status);
        if (UDFCleanUpFile__(Vcb, Target) & UDF_FREE_FILEINFO)
            MyFreePool__(Target);
        Complete = TRUE;
    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        if (!Complete)
        {
            /* Creation has already published a slot. A failed handoff or
             * write cannot safely authorize reuse of uncertain reservations. */
            Vcb->FcbDetachFailed = TRUE;
            UDFCowFail(Vcb, _SEH2_AbnormalTermination() ? STATUS_IO_DEVICE_ERROR : status);
        }
    }
    _SEH2_END;
    return status;
}

/* Create a new name for an opened file. */
NTSTATUS
UDFHardLinkFile__(IN PIRP_CONTEXT IrpContext,
                  IN PVCB Vcb,
                  IN BOOLEAN IgnoreCase,
                  IN OUT BOOLEAN *Replace,
                  IN PUNICODE_STRING fn,
                  IN OUT PUDF_FILE_INFO DirInfo1,
                  IN OUT PUDF_FILE_INFO DirInfo2,
                  IN OUT PUDF_FILE_INFO FileInfo)
{
    PUDF_FILE_INFO FileInfo2 = NULL;
    NTSTATUS status, closeStatus;
    uint_di i = 0;
    BOOLEAN Recovery = FALSE, SameFE;
    ULONGLONG NewFidUniqueId;

    ValidateFileInfo(DirInfo1);
    ValidateFileInfo(DirInfo2);
    ValidateFileInfo(FileInfo);
    status = UDFDeleteSyncStatus(UDFVolumeWriteFailureStatus(Vcb));
    if (!NT_SUCCESS(status))
        return status;
    if (!FileInfo->Dloc || !FileInfo->FileIdent || !FileInfo->Dloc->FileEntry ||
        (FileInfo->FileIdent->fileCharacteristics & FILE_DELETED) ||
        (FileInfo->Dloc->FE_Flags & (UDF_FE_FLAG_RETIRING | UDF_FE_FLAG_FREE_DEFERRED |
                                    UDF_FE_FLAG_UNDER_INIT)))
        return STATUS_FILE_DELETED;
    if (FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_NEW_UNPUBLISHED)
    {
        status = UDFFlushFile__(IrpContext, Vcb, FileInfo, 0);
        if (status == STATUS_PENDING)
            return STATUS_IO_DEVICE_ERROR;
        if (!NT_SUCCESS(status))
            return status;
    }
    if (!UDFGetFileLinkCount(FileInfo))
        return STATUS_FILE_DELETED;
    if (UDFGetFileLinkCount(FileInfo) >= UDF_MAX_LINK_COUNT)
        return STATUS_TOO_MANY_LINKS;
    if (DirInfo1 == DirInfo2 &&
        NT_SUCCESS(UDFFindFile(Vcb, IgnoreCase, TRUE, fn, DirInfo2, &i)) && i == FileInfo->Index)
        return STATUS_OBJECT_NAME_COLLISION;

    status = UDFAllocateFileUID(IrpContext, Vcb, &NewFidUniqueId);
    if (status == STATUS_PENDING)
        return STATUS_IO_DEVICE_ERROR;
    if (!NT_SUCCESS(status))
        return status;

HLinkRetry:
    FileInfo2 = NULL;
    status = UDFCreateFile__(IrpContext, Vcb, IgnoreCase, fn, UDFGetFileEALength(FileInfo),
                            0, FileInfo->Dloc->FileEntry->tagIdent == TID_EXTENDED_FILE_ENTRY,
                            TRUE, DirInfo2, &FileInfo2);
    if (status == STATUS_PENDING)
        goto uncertain;
    if (NT_SUCCESS(status))
    {
        if (!FileInfo2)
            goto uncertain;
        status = UDFCommitHardLink(IrpContext, Vcb, FileInfo, FileInfo2, DirInfo2,
                                  UDFDirIndex(DirInfo1->Dloc->DirIndex, FileInfo->Index),
                                  UDFDirIndex(DirInfo2->Dloc->DirIndex, FileInfo2->Index),
                                  NewFidUniqueId);
        if (NT_SUCCESS(status))
            *Replace = Recovery;
        return status;
    }
    if (FileInfo2)
    {
        if (!(UDFCleanUpFile__(Vcb, FileInfo2) & UDF_FREE_FILEINFO))
            return status;
        MyFreePool__(FileInfo2);
        FileInfo2 = NULL;
    }
    if (status != STATUS_ACCESS_DENIED)
        return status;
    if (!*Replace || Recovery)
        return STATUS_OBJECT_NAME_COLLISION;

    Recovery = TRUE;
    status = UDFOpenFile__(IrpContext, Vcb, IgnoreCase, TRUE, fn, DirInfo2, &FileInfo2, NULL);
    if (status == STATUS_PENDING)
        goto uncertain;
    if (!NT_SUCCESS(status))
    {
        if (FileInfo2 && (UDFCleanUpFile__(Vcb, FileInfo2) & UDF_FREE_FILEINFO))
            MyFreePool__(FileInfo2);
        return status;
    }
    if (!FileInfo2)
        goto uncertain;
    status = UDFDoesOSAllowFileToBeTargetForHLink__(FileInfo2);
    if (status == STATUS_PENDING)
        goto uncertain;
    SameFE = FileInfo->Dloc == FileInfo2->Dloc;
    if (NT_SUCCESS(status) && !SameFE)
        status = UDFUnlinkFile__(IrpContext, Vcb, FileInfo2, TRUE);
    if (status == STATUS_PENDING)
        goto uncertain;
    closeStatus = UDFCloseFile__(IrpContext, Vcb, FileInfo2);
    if (closeStatus == STATUS_PENDING)
        goto uncertain;
    if (!NT_SUCCESS(closeStatus))
        return closeStatus;
    if (UDFCleanUpFile__(Vcb, FileInfo2) & UDF_FREE_FILEINFO)
        MyFreePool__(FileInfo2);
    if (!NT_SUCCESS(status))
        return status;
    if (SameFE)
    {
        *Replace = FALSE;
        return STATUS_SUCCESS;
    }
    if (UDFGetFileLinkCount(FileInfo) < 1)
        return STATUS_ACCESS_DENIED;
    goto HLinkRetry;

uncertain:
    Vcb->FcbDetachFailed = TRUE;
    UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
    return STATUS_IO_DEVICE_ERROR;
} // end UDFHardLinkFile__()

/* Retire an unpublished ordinary or root/stream FE. Its data mapping aliases the
 * FE sector on disk, but owns a distinct pool allocation. Remove the cache
 * owner before freeing memory or returning the physical reservation. */
static VOID
UDFDiscardPrivateRoot(PVCB Vcb, PUDF_FILE_INFO FileInfo, BOOLEAN WriteAttempted)
{
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;
    EXTENT_INFO Fe = Dloc->FELoc;
    PEXTENT_MAP Data = Dloc->DataLoc.Mapping;
    tag *Entry = Dloc->FileEntry;
    NTSTATUS status = UDFRemoveDloc(Vcb, Dloc);

    if (!NT_SUCCESS(status))
    {
        /* Still indexed: do not destroy the cache's owner. */
        UDFCowFail(Vcb, status);
        return;
    }
    _SEH2_TRY
    {
        /* A failed/raised sequential write can have advanced media state.
         * Retain its reservation rather than advertise uncertain space. */
        if (!WriteAttempted)
            UDFFreeFESpace(Vcb, NULL, &Fe);
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination())
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        if (Data)
            MyFreePool__(Data);
        MyFreePool__(Fe.Mapping);
        MyFreePool__(Entry);
        if (FileInfo->FileIdent)
            MyFreePool__(FileInfo->FileIdent);
        MyFreePool__(FileInfo);
    }
    _SEH2_END;
}

/* Allocate a private in-ICB FE. The caller receives an open FileInfo only
 * on success; a failed creation must not publish the stream owner link. */
NTSTATUS
UDFCreateRootFile__(IN PIRP_CONTEXT IrpContext,
                    IN PVCB Vcb,
                    IN uint32 PartNum,
                    IN uint32 ExtAttrSz,
                    IN uint32 ImpUseLen,
                    IN BOOLEAN Extended,
                    OUT PUDF_FILE_INFO *_FileInfo)
{
    NTSTATUS status;
    PUDF_FILE_INFO FileInfo;
    SIZE_T WrittenBytes = 0;
    ULONGLONG NewUniqueId;
    BOOLEAN WriteAttempted = FALSE;
    BOOLEAN Published = FALSE, Built = FALSE;

    *_FileInfo = NULL;
    UNREFERENCED_PARAMETER(ImpUseLen);
    status = UDFAllocateFileUID(IrpContext, Vcb, &NewUniqueId);
    if (!NT_SUCCESS(status))
        return status;

    FileInfo = (PUDF_FILE_INFO)MyAllocatePoolTag__(UDF_FILE_INFO_MT,
                                                  sizeof(UDF_FILE_INFO), MEM_FINF_TAG);
    if (!FileInfo)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(FileInfo, sizeof(UDF_FILE_INFO));
    FileInfo->NextLinkedFile = FileInfo->PrevLinkedFile = FileInfo;
    _SEH2_TRY
    {
        status = UDFBuildFileEntry(IrpContext, Vcb, NULL, FileInfo, PartNum,
                                   ICB_FLAG_AD_IN_ICB, ExtAttrSz, Extended);
        if (!NT_SUCCESS(status))
            try_return(status);
        Built = TRUE;
        UDFCowDataHintInvalidate(FileInfo->Dloc);
        FileInfo->Dloc->DataLoc.Mapping = UDFExtentToMapping(&FileInfo->Dloc->FELoc.Mapping[0]);
        if (!FileInfo->Dloc->DataLoc.Mapping)
            try_return(status = STATUS_INSUFFICIENT_RESOURCES);
        FileInfo->Dloc->DataLoc.Length = 0;
        FileInfo->Dloc->DataLoc.Offset = FileInfo->Dloc->FileEntryLen;
        UDFSetFileUID(FileInfo, NewUniqueId);
        UDFSetFileSize(FileInfo, 0);
        UDFIncFileLinkCount(FileInfo);
        UDFUpdateCreateTime(Vcb, FileInfo);
        if (!Vcb->ZBuffer)
            try_return(status = STATUS_INVALID_PARAMETER);
        UDFCowDataHintInvalidate(FileInfo->Dloc);
        FileInfo->Dloc->DataLoc.Mapping[0].extLength &= UDF_EXTENT_LENGTH_MASK;
        FileInfo->Dloc->FELoc.Mapping[0].extLength &= UDF_EXTENT_LENGTH_MASK;
        WriteAttempted = TRUE;
        status = UDFWriteData(IrpContext, Vcb, TRUE,
                              ((int64)FileInfo->Dloc->FELoc.Mapping[0].extLocation) << Vcb->SectorShift,
                              Vcb->SectorSize, FALSE, Vcb->ZBuffer, &WrittenBytes);
        status = UDFExactWriteStatus(status, WrittenBytes, Vcb->SectorSize);
        if (!NT_SUCCESS(status))
            try_return(status);

        UDFReferenceFile__(FileInfo);
        UDFReleaseDloc(Vcb, FileInfo->Dloc);
        *_FileInfo = FileInfo;
        Published = TRUE;
    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        if (!Published)
        {
            if (WriteAttempted)
                UDFCowFail(Vcb, _SEH2_AbnormalTermination() ? STATUS_IO_DEVICE_ERROR : status);
            if (Built)
                UDFDiscardPrivateRoot(Vcb, FileInfo, WriteAttempted);
            else if (!FileInfo->Dloc)
                MyFreePool__(FileInfo);
        }
    }
    _SEH2_END;
    return status;
} // end UDFCreateRootFile__()

/*
    This routine tries to create StreamDirectory associated with given file
    Caller should use UDFCleanUpFile__ if returned status != STATUS_SUCCESS
 */
NTSTATUS
UDFCreateStreamDir__(IN PIRP_CONTEXT IrpContext,
                     IN PVCB Vcb,
                     IN PUDF_FILE_INFO FileInfo,   // file containing stream-dir
                     OUT PUDF_FILE_INFO *_SDirInfo // this is to be filled & doesn't contain
                                                   // any pointers
)
{
    NTSTATUS status;
    PUDF_FILE_INFO SDirInfo;
    uint16 Ident;

    *_SDirInfo = NULL;
    ValidateFileInfo(FileInfo);
    // check currently recorded UDF revision
    if (!UDFIsStreamsSupported(Vcb))
        return STATUS_INVALID_PARAMETER;
    // check if we are allowed to associate Stream Dir with this file
    if ((FileInfo->ParentFile && UDFIsAStreamDir(FileInfo->ParentFile)) ||
        UDFHasAStreamDir(FileInfo))
        return STATUS_FILE_DELETED;
    // check if we have Deleted SDir
    if (FileInfo->Dloc->SDirInfo && UDFIsSDirDeleted(FileInfo->Dloc->SDirInfo))
        return STATUS_ACCESS_DENIED;
    // check if this file has ExtendedFileEntry
    if ((Ident = FileInfo->Dloc->FileEntry->tagIdent) != TID_EXTENDED_FILE_ENTRY)
    {
        if (!NT_SUCCESS(status = UDFConvertFEToExtended(IrpContext, Vcb, FileInfo)))
            return status;
    }

    uint32 PartNum = UDFGetRefPartNumByPhysLba(Vcb, FileInfo->Dloc->FELoc.Mapping[0].extLocation);
    // create stream directory file
    if (!NT_SUCCESS(status = UDFCreateRootFile__(IrpContext, Vcb, PartNum, 0, 0, TRUE, &SDirInfo)))
        return status;
    // link objects
    SDirInfo->ParentFile = FileInfo;
    // record directory structure
    SDirInfo->Dloc->FE_Flags |= (UDF_FE_FLAG_FE_MODIFIED | UDF_FE_FLAG_IS_SDIR);

    status = UDFRecordDirectory__(IrpContext, Vcb, SDirInfo);
    UDFIncFileCounter(Vcb);
    UDFDecDirCounter(Vcb);

    InterlockedIncrement((PLONG)&FileInfo->OpenCount);
    if (!NT_SUCCESS(status))
    {
        UDFUnlinkFile__(IrpContext, Vcb, SDirInfo, TRUE);
        UDFCloseFile__(IrpContext, Vcb, SDirInfo);
        UDFCleanUpFile__(Vcb, SDirInfo);
        MyFreePool__(SDirInfo);
        ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))->streamDirectoryICB.extLength = 0;
        ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))
            ->streamDirectoryICB.extLocation.partitionReferenceNum = 0;
        ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))
            ->streamDirectoryICB.extLocation.logicalBlockNum = 0;
        return status;
    }
    *_SDirInfo = SDirInfo;
    // do some init
    ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))->streamDirectoryICB.extLength =
        Vcb->SectorSize;
    ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))
        ->streamDirectoryICB.extLocation.partitionReferenceNum = (uint16)PartNum;
    ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))
        ->streamDirectoryICB.extLocation.logicalBlockNum =
        UDFPhysLbaToPart(Vcb, PartNum, SDirInfo->Dloc->FELoc.Mapping[0].extLocation);

    if (SDirInfo->Dloc->FileEntry->tagIdent == TID_FILE_ENTRY)
    {
        ((PFILE_ENTRY)(SDirInfo->Dloc->FileEntry))->icbTag.fileType = UDF_FILE_TYPE_STREAMDIR;
        ((PFILE_ENTRY)(SDirInfo->Dloc->FileEntry))->uniqueID =
            ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))->uniqueID;
    }
    else
    {
        ((PEXTENDED_FILE_ENTRY)(SDirInfo->Dloc->FileEntry))->icbTag.fileType =
            UDF_FILE_TYPE_STREAMDIR;
        ((PEXTENDED_FILE_ENTRY)(SDirInfo->Dloc->FileEntry))->uniqueID =
            ((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))->uniqueID;
    }

    UDFDecFileLinkCount(SDirInfo);
    FileInfo->Dloc->FE_Flags |= (UDF_FE_FLAG_FE_MODIFIED | UDF_FE_FLAG_HAS_SDIR);
    // open & finalize linkage
    FileInfo->Dloc->SDirInfo = SDirInfo;
    return STATUS_SUCCESS;
} // end UDFCreateStreamDir__()

/*
    This routine opens Stream Directory associated with file specified
 */
NTSTATUS
UDFOpenStreamDir__(IN PIRP_CONTEXT IrpContext,
                   IN PVCB Vcb,
                   IN PUDF_FILE_INFO FileInfo,   // file containing stream-dir
                   OUT PUDF_FILE_INFO *_SDirInfo // this is to be filled & doesn't contain
                                                 // any pointers
)
{
    NTSTATUS status;
    PUDF_FILE_INFO SDirInfo;
    uint16 Ident;

    *_SDirInfo = NULL;
    ValidateFileInfo(FileInfo);
    if (FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_RETIRING)
        return STATUS_SHARING_PAUSED;
    // check if this file has ExtendedFileEntry
    if ((Ident = FileInfo->Dloc->FileEntry->tagIdent) != TID_EXTENDED_FILE_ENTRY)
    {
        return STATUS_NOT_FOUND;
    }
    if ((SDirInfo = FileInfo->Dloc->SDirInfo))
    {
        if (SDirInfo->Dloc && (SDirInfo->Dloc->FE_Flags & UDF_FE_FLAG_RETIRING))
            return STATUS_SHARING_PAUSED;
        // it is already opened. Good...

        // check if we have Deleted SDir
        if (FileInfo->Dloc->SDirInfo && UDFIsSDirDeleted(FileInfo->Dloc->SDirInfo))
            return STATUS_FILE_DELETED;
        return UDFOpenCachedFileInfo(Vcb, FileInfo, 0, SDirInfo, NULL, _SDirInfo);
    }
    // normal open
    if (!((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))->streamDirectoryICB.extLength)
        return STATUS_NOT_FOUND;
    SDirInfo = (PUDF_FILE_INFO)MyAllocatePoolTag__(UDF_FILE_INFO_MT,
                                                   sizeof(UDF_FILE_INFO),
                                                   MEM_SDFINF_TAG);
    if (!SDirInfo)
        return STATUS_INSUFFICIENT_RESOURCES;
    *_SDirInfo = SDirInfo;
    status = UDFOpenRootFile__(IrpContext,
                               Vcb,
                               &(((PEXTENDED_FILE_ENTRY)(FileInfo->Dloc->FileEntry))
                                     ->streamDirectoryICB.extLocation),
                               SDirInfo);
    if (!NT_SUCCESS(status))
        return status;
    // open & finalize linkage
    FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_HAS_SDIR;
    SDirInfo->Dloc->FE_Flags |= UDF_FE_FLAG_IS_SDIR;
    FileInfo->Dloc->SDirInfo = SDirInfo;
    SDirInfo->ParentFile = FileInfo;

    InterlockedIncrement((PLONG)&FileInfo->OpenCount);

    return STATUS_SUCCESS;
} // end UDFOpenStreamDir__()

/*
    This routine records VAT & VAT Icb at the end of session
 */
/* Split the old image without trusting either the fixed header or the
 * variable implementation-use length. The caller preserves the entire header. */
static BOOLEAN
UDFVatImageLayout(uint32 Type, const int8 *Image, uint32 Bytes,
                  uint32 *Header, uint32 *Table)
{
    if (Type == UDF_VIRTUAL_MAP15)
        *Header = sizeof(struct VirtualAllocationTable15);
    else if (Type == UDF_VIRTUAL_MAP20)
    {
        const struct VirtualAllocationTable20 *hdr = (const struct VirtualAllocationTable20 *)Image;
        if (Bytes < sizeof(*hdr))
            return FALSE;
        *Header = hdr->lengthHeader;
        if (*Header < sizeof(*hdr) || hdr->lengthImpUse > *Header - sizeof(*hdr))
            return FALSE;
    }
    else
        return FALSE;
    if (*Header > Bytes || (Bytes - *Header) % sizeof(uint32))
        return FALSE;
    *Table = Bytes - *Header;
    return TRUE;
}

/* Keep packet arithmetic representable, including the interpacket gap. */
static BOOLEAN
UDFVatPacketSector(PVCB Vcb, uint32 *Nwa, uint32 *Offset, uint32 *Lba)
{
    if (*Offset >= PACKETSIZE_UDF || *Offset >= MAXULONG - *Nwa ||
        *Nwa + *Offset > Vcb->LastPossibleLBA)
        return FALSE;
    if (*Offset + 1 == PACKETSIZE_UDF && *Nwa > MAXULONG - (PACKETSIZE_UDF + 7))
        return FALSE;
    *Lba = *Nwa + *Offset;
    if (*Offset + 1 == PACKETSIZE_UDF)
    {
        *Nwa += PACKETSIZE_UDF + 7;
        *Offset = 0;
    }
    else
        ++*Offset;
    return TRUE;
}

static NTSTATUS
UDFRecordVATInternal(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN uint32 *Vat,
                     OUT int8 **OldOut, OUT int8 **NewOut, OUT PBOOLEAN Mutated)
{
    uint32 PartNdx = Vcb->VatPartNdx, root, Type, OldLen, OldTable, hdrLen, VatLen;
    uint32 i, count, total, BS = Vcb->SectorSize, NWA, PacketOffset = 0, lba, off;
    uint32 stride, allocLength, blocks, entries;
    int64 oldSize;
    int8 *Old, *New, *table, zero = 0;
    NTSTATUS status;
    SIZE_T WrittenBytes;
    PUDF_FILE_INFO FileInfo = Vcb->VatFileInfo;
    PUDF_DATALOC_INFO Dloc;
    PEXTENT_MAP Mapping, allocMap;

    if (!Vat || !FileInfo || !(Dloc = FileInfo->Dloc) || !Dloc->FileEntry ||
        !Dloc->FELoc.Mapping || !Dloc->DataLoc.Mapping || !Vcb->Partitions ||
        PartNdx >= Vcb->PartitionMaps || !BS || Vcb->SectorShift >= 32 ||
        BS != (1UL << Vcb->SectorShift) || Vcb->VatCount > Vcb->FSBM_BitCount)
        return STATUS_FILE_CORRUPT_ERROR;
    root = Vcb->Partitions[PartNdx].PartitionRoot;
    Type = Vcb->Partitions[PartNdx].PartitionType;
    if ((Type != UDF_VIRTUAL_MAP15 && Type != UDF_VIRTUAL_MAP20) ||
        (!Vcb->BitmapFcb && !Vcb->FSBM_Bitmap) ||
        Vcb->SessionEndLba < root || Vcb->SessionEndLba - root >= Vcb->FSBM_BitCount ||
        Dloc->FELoc.Mapping[0].extLocation < root ||
        !UDFVatGeometryValid(Vcb, root, 0))
        return STATUS_FILE_CORRUPT_ERROR;
    oldSize = UDFGetFileSize(FileInfo);
    if (oldSize <= 0 || oldSize > MAXULONG ||
        (uint64)oldSize > (uint64)Vcb->FSBM_BitCount * sizeof(uint32) + 0xffff)
        return STATUS_FILE_CORRUPT_ERROR;
    OldLen = (uint32)oldSize;
    Old = (int8 *)DbgAllocatePool(PagedPool, OldLen);
    if (!Old)
        return STATUS_INSUFFICIENT_RESOURCES;
    *OldOut = Old;
    status = UDFReadFile__(IrpContext, Vcb, FileInfo, 0, OldLen, FALSE, Old);
    if (!NT_SUCCESS(status) || status == STATUS_PENDING)
        return status == STATUS_PENDING ? STATUS_DEVICE_DATA_ERROR : status;
    if (!UDFVatImageLayout(Type, Old, OldLen, &hdrLen, &OldTable) ||
        !UDFVatGeometryValid(Vcb, root, OldTable))
        return STATUS_FILE_CORRUPT_ERROR;
    count = max(max(Vcb->VatCount, OldTable / sizeof(uint32)), Vcb->SessionEndLba - root + 1);
    if (count > (MAXULONG - hdrLen) / sizeof(uint32))
        return STATUS_FILE_CORRUPT_ERROR;
    VatLen = count * sizeof(uint32);
    if (!UDFVatGeometryValid(Vcb, root, VatLen))
        return STATUS_FILE_CORRUPT_ERROR;
    total = VatLen + hdrLen;
    New = (int8 *)DbgAllocatePool(PagedPool, total);
    if (!New)
        return STATUS_INSUFFICIENT_RESOURCES;
    *NewOut = New;
    if (Type == UDF_VIRTUAL_MAP15)
    {
        struct VirtualAllocationTable15 *hdr = (struct VirtualAllocationTable15 *)(New + VatLen);
        RtlCopyMemory(hdr, Old + OldTable, hdrLen);
        hdr->previousVATICB = Dloc->FELoc.Mapping[0].extLocation - root;
        UDFSetEntityID_imp(&hdr->ident, UDF_ID_ALLOC);
        table = New;
    }
    else
    {
        struct VirtualAllocationTable20 *hdr = (struct VirtualAllocationTable20 *)New;
        RtlCopyMemory(hdr, Old, hdrLen);
        hdr->previousVatICBLoc = Dloc->FELoc.Mapping[0].extLocation - root;
        hdr->minReadRevision = Vcb->minUDFReadRev;
        hdr->minWriteRevision = Vcb->minUDFWriteRev;
        hdr->maxWriteRevision = Vcb->maxUDFWriteRev;
        hdr->numFIDSFiles = Vcb->numFiles;
        hdr->numFIDSDirectories = Vcb->numDirs;
        table = New + hdrLen;
    }
    RtlCopyMemory(table, Vat, VatLen);
    /* Synchronize the staged image, not the still-owned live VAT. */
    for (i = 0; i < min(Vcb->VatCount, count); i++)
    {
        uint32 freeEntry = UDF_VAT_FREE_ENTRY;
        if (Vcb->BitmapFcb ? UDFIsBitmapBitFree(Vcb, i) : UDFGetFreeBit(Vcb->FSBM_Bitmap, i))
            RtlCopyMemory(table + (SIZE_T)i * sizeof(uint32), &freeEntry, sizeof(freeEntry));
    }
    UDFUnpinBitmapPage(Vcb);

    /* From here, a failed operation may have changed on-disk sequential
     * state or an in-memory allocation map. Do not replay it automatically. */
    *Mutated = TRUE;
    Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
    if (total != OldLen)
    {
        status = UDFResizeFile__(IrpContext, Vcb, FileInfo, total);
        if (!NT_SUCCESS(status) || status == STATUS_PENDING)
            return status == STATUS_PENDING ? STATUS_DEVICE_DATA_ERROR : status;
        if (!Dloc->DataLoc.Mapping)
            return STATUS_FILE_CORRUPT_ERROR;
        if ((((PFILE_ENTRY)Dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK) != ICB_FLAG_AD_IN_ICB)
            UDFMarkSpaceAsXXX(Vcb, Dloc, Dloc->DataLoc.Mapping, AS_DISCARDED);
    }
    NWA = Vcb->NWA;
    if ((((PFILE_ENTRY)Dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK) == ICB_FLAG_AD_IN_ICB)
    {
        if (!UDFVatPacketSector(Vcb, &NWA, &PacketOffset, &lba))
            return STATUS_DISK_FULL;
        status = UDFWriteData(IrpContext, Vcb, TRUE, ((uint64)lba) << Vcb->SectorShift,
                              1, FALSE, &zero, &WrittenBytes);
        if (!NT_SUCCESS(status) || status == STATUS_PENDING || WrittenBytes != 1)
            return NT_SUCCESS(status) ? STATUS_DEVICE_DATA_ERROR : status;
        if (!UDFVatPacketSector(Vcb, &NWA, &PacketOffset, &lba) || lba < root)
            return STATUS_DISK_FULL;
        UDFCowDataHintInvalidate(Dloc);
        Dloc->FELoc.Mapping[0].extLocation = Dloc->DataLoc.Mapping[0].extLocation = lba;
        Dloc->FELoc.Modified = TRUE;
        ((PFILE_ENTRY)Dloc->FileEntry)->descTag.tagLocation = lba - root;
        status = UDFWriteFile__(IrpContext, Vcb, FileInfo, 0, total, FALSE, New, &WrittenBytes);
        if (!NT_SUCCESS(status) || status == STATUS_PENDING || WrittenBytes != total)
            return NT_SUCCESS(status) ? STATUS_DEVICE_DATA_ERROR : status;
        return UDFFlushFile__(IrpContext, Vcb, FileInfo, 0);
    }

    UDFCowDataHintInvalidate(Dloc);
    status = UDFUnPackMapping(Vcb, &Dloc->DataLoc);
    if (!NT_SUCCESS(status))
        return status;
    Mapping = Dloc->DataLoc.Mapping;
    entries = total / BS + ((total % BS) != 0);
    for (i = 0; i < entries; i++)
        if ((Mapping[i].extLength & UDF_EXTENT_LENGTH_MASK) != BS)
            return STATUS_FILE_CORRUPT_ERROR;
    if (Mapping[entries].extLength)
        return STATUS_FILE_CORRUPT_ERROR;
    /* Never compare across the old image boundary or skip a sparse run. */
    off = 0;
    for (i = 0; off < total; i++)
    {
        uint32 bytes = min(BS, total - off);
        if ((Mapping[i].extLength >> 30) != EXTENT_RECORDED_ALLOCATED ||
            off > OldLen || bytes > OldLen - off ||
            RtlCompareMemory(Old + off, New + off, bytes) != bytes)
        {
            if (!UDFVatPacketSector(Vcb, &NWA, &PacketOffset, &lba))
                return STATUS_DISK_FULL;
            Mapping[i].extLocation = lba;
            Mapping[i].extLength &= UDF_EXTENT_LENGTH_MASK;
            status = UDFWriteFile__(IrpContext, Vcb, FileInfo, off, bytes, FALSE, New + off, &WrittenBytes);
            if (!NT_SUCCESS(status) || status == STATUS_PENDING || WrittenBytes != bytes)
                return NT_SUCCESS(status) ? STATUS_DEVICE_DATA_ERROR : status;
        }
        off += bytes;
    }
    UDFCowDataHintInvalidate(Dloc);
    UDFPackMapping(Vcb, &Dloc->DataLoc);
    count = UDFGetMappingLength(Dloc->DataLoc.Mapping) / sizeof(EXTENT_MAP) - 1;
    switch (((PFILE_ENTRY)Dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK)
    {
        case ICB_FLAG_AD_SHORT: stride = sizeof(SHORT_AD); break;
        case ICB_FLAG_AD_LONG: stride = sizeof(LONG_AD); break;
        default: return STATUS_INVALID_PARAMETER;
    }
    if (Dloc->FileEntryLen >= BS)
        return STATUS_FILE_CORRUPT_ERROR;
    status = UDFPlanAllocDescs(BS, BS - Dloc->FileEntryLen, stride, count, &allocLength, &blocks);
    if (!NT_SUCCESS(status))
        return status;
    /* The FE occupies the first full block. Stage the continuation map
     * before replacing the original owner, using the shared writer's plan. */
    allocMap = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                               (blocks + 2) * sizeof(EXTENT_MAP), MEM_EXTMAP_TAG);
    if (!allocMap)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(allocMap, (blocks + 2) * sizeof(EXTENT_MAP));
    for (i = 1; i <= blocks; i++)
    {
        if (!UDFVatPacketSector(Vcb, &NWA, &PacketOffset, &allocMap[i].extLocation))
        {
            MyFreePool__(allocMap);
            return STATUS_DISK_FULL;
        }
        allocMap[i].extLength = BS;
    }
    if (!PacketOffset && !blocks)
    {
        if (!UDFVatPacketSector(Vcb, &NWA, &PacketOffset, &lba))
        {
            MyFreePool__(allocMap);
            return STATUS_DISK_FULL;
        }
        /* Publish the fully initialized map only after padding succeeds.
         * The temporary owner is released even if lower I/O raises. */
        _SEH2_TRY
        {
            status = UDFWriteData(IrpContext, Vcb, TRUE, ((uint64)lba) << Vcb->SectorShift,
                                  1, FALSE, &zero, &WrittenBytes);
        }
        _SEH2_FINALLY
        {
            if (_SEH2_AbnormalTermination())
                MyFreePool__(allocMap);
        }
        _SEH2_END;
        if (!NT_SUCCESS(status) || status == STATUS_PENDING || WrittenBytes != 1)
        {
            MyFreePool__(allocMap);
            return NT_SUCCESS(status) ? STATUS_DEVICE_DATA_ERROR : status;
        }
    }
    if (!UDFVatPacketSector(Vcb, &NWA, &PacketOffset, &lba) || lba < root)
    {
        MyFreePool__(allocMap);
        return STATUS_DISK_FULL;
    }
    allocMap[0].extLocation = lba;
    allocMap[0].extLength = BS;
    if (Dloc->AllocLoc.Mapping)
        MyFreePool__(Dloc->AllocLoc.Mapping);
    Dloc->AllocLoc.Mapping = allocMap;
    Dloc->AllocLoc.Offset = Dloc->FileEntryLen;
    Dloc->AllocLoc.Length = allocLength;
    Dloc->AllocLoc.Modified = TRUE;
    Dloc->FELoc.Mapping[0].extLocation = lba;
    Dloc->FELoc.Modified = Dloc->DataLoc.Modified = TRUE;
    ((PFILE_ENTRY)Dloc->FileEntry)->descTag.tagLocation = lba - root;
    return UDFFlushFile__(IrpContext, Vcb, FileInfo, 0);
}

NTSTATUS
UDFRecordVAT(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
{
    int8 *Old = NULL, *New = NULL;
    uint32 *Vat = Vcb->Vat;
    BOOLEAN Mutated = FALSE;
    NTSTATUS status = STATUS_UNSUCCESSFUL;

    if (!NT_SUCCESS(Vcb->VatRecordError))
        return Vcb->VatRecordError;
    if (!Vat)
        return STATUS_INVALID_PARAMETER;
    /* The recorder accesses the physical VAT file without VAT relocation.
     * Its owner remains live until all I/O has completed successfully. */
    Vcb->Vat = NULL;
    _SEH2_TRY
    {
        status = UDFRecordVATInternal(IrpContext, Vcb, Vat, &Old, &New, &Mutated);
        if (status == STATUS_PENDING)
            status = STATUS_DEVICE_DATA_ERROR;
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination() || !NT_SUCCESS(status))
        {
            Vcb->Vat = Vat;
            if (Mutated)
            {
                Vcb->VatRecordError = _SEH2_AbnormalTermination() ? STATUS_UNEXPECTED_IO_ERROR : status;
                Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
            }
        }
        else
            DbgFreePool(Vat);
        if (Old)
            DbgFreePool(Old);
        if (New)
            DbgFreePool(New);
        UDFUnpinBitmapPage(Vcb);
    }
    _SEH2_END;
    return status;
}

/* Preflight both the requested logical sectors and the destination range.
 * Do not advance the initialized count or mutate a prefix on failure. */
NTSTATUS
UDFUpdateVAT(IN void *_Vcb, IN uint32 Lba, IN uint32 *RelocTab, IN uint32 BCount)
{
    PVCB Vcb = (PVCB)_Vcb;
    uint32 root, next, i, cur, count;

    if (!Vcb->Vat || !BCount)
        return STATUS_SUCCESS;
    if (!Vcb->Partitions || Vcb->VatPartNdx >= Vcb->PartitionMaps ||
        Vcb->VatCount > Vcb->FSBM_BitCount)
        return STATUS_FILE_CORRUPT_ERROR;
    root = Vcb->Partitions[Vcb->VatPartNdx].PartitionRoot;
    if (!UDFVatGeometryValid(Vcb, root, 0))
        return STATUS_FILE_CORRUPT_ERROR;
    next = Vcb->NWA - root;
    if (BCount > Vcb->FSBM_BitCount - next)
        return STATUS_DISK_FULL;
    if (!RelocTab && (Lba < root || BCount - 1 > MAXULONG - Lba))
        return STATUS_MEDIA_WRITE_PROTECTED;
    for (i = 0; i < BCount; i++)
    {
        cur = RelocTab ? RelocTab[i] : Lba + i;
        if (cur < root || cur - root >= Vcb->FSBM_BitCount)
            return STATUS_MEDIA_WRITE_PROTECTED;
    }
    count = Vcb->VatCount;
    for (i = 0; i < BCount; i++)
    {
        cur = (RelocTab ? RelocTab[i] : Lba + i) - root;
        Vcb->Vat[cur] = next + i;
        count = max(count, cur + 1);
    }
    Vcb->VatCount = count;
    return STATUS_SUCCESS;
} // end UDFUpdateVAT()

/*
    This routine converts file's FE to extended form.
    It is needed for stream creation.
 */
NTSTATUS
UDFConvertFEToExtended(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo)
{
    PEXTENDED_FILE_ENTRY ExFileEntry;
    PFILE_ENTRY FileEntry;
    uint32 Length, NewLength, l;
    NTSTATUS status;
    SIZE_T WrittenBytes;

    if (!FileInfo)
        return STATUS_INVALID_PARAMETER;
    ValidateFileInfo(FileInfo);
    status = UDFFlushDirectoryAppend(IrpContext, Vcb, FileInfo);
    if (!NT_SUCCESS(status))
        return status;
    if (FileInfo->Dloc->FileEntry->tagIdent == TID_EXTENDED_FILE_ENTRY)
        return STATUS_SUCCESS;
    if (FileInfo->Dloc->FileEntry->tagIdent != TID_FILE_ENTRY)
        return STATUS_INVALID_PARAMETER;

    /*    if (!NT_SUCCESS(status = UDFFlushFile__(Vcb, FileInfo)))
        return status;*/

    Length = FileInfo->Dloc->FileEntryLen;
    NewLength = Length - sizeof(FILE_ENTRY) + sizeof(EXTENDED_FILE_ENTRY);
    ExFileEntry = (PEXTENDED_FILE_ENTRY)MyAllocatePoolTag__(NonPagedPool,
                                                            max(NewLength, Vcb->SectorSize),
                                                            MEM_XFE_TAG);
    if (!ExFileEntry)
        return STATUS_INSUFFICIENT_RESOURCES;
    FileEntry = (PFILE_ENTRY)(FileInfo->Dloc->FileEntry);
    RtlZeroMemory(ExFileEntry, max(NewLength, Vcb->SectorSize));

    ExFileEntry->descTag.tagIdent = TID_EXTENDED_FILE_ENTRY;
    ExFileEntry->icbTag = FileEntry->icbTag;
    ExFileEntry->uid = FileEntry->uid;
    ExFileEntry->gid = FileEntry->gid;
    ExFileEntry->permissions = FileEntry->permissions;
    ExFileEntry->fileLinkCount = FileEntry->fileLinkCount;
    ExFileEntry->recordFormat = FileEntry->recordFormat;
    ExFileEntry->recordDisplayAttr = FileEntry->recordDisplayAttr;
    ExFileEntry->recordLength = FileEntry->recordLength;
    ExFileEntry->informationLength = FileEntry->informationLength;
    ExFileEntry->logicalBlocksRecorded = FileEntry->logicalBlocksRecorded;
    ExFileEntry->accessTime = FileEntry->accessTime;
    ExFileEntry->modificationTime = FileEntry->modificationTime;
    ExFileEntry->attrTime = FileEntry->attrTime;
    ExFileEntry->checkpoint = FileEntry->checkpoint;
    ExFileEntry->extendedAttrICB = FileEntry->extendedAttrICB;
    ExFileEntry->impIdent = FileEntry->impIdent;
    ExFileEntry->uniqueID = FileEntry->uniqueID;
    ExFileEntry->lengthExtendedAttr = FileEntry->lengthExtendedAttr;
    ExFileEntry->lengthAllocDescs = FileEntry->lengthAllocDescs;
    RtlCopyMemory(ExFileEntry + 1, FileEntry + 1, FileEntry->lengthExtendedAttr);
    RtlCopyMemory((int8 *)(ExFileEntry + 1) + FileEntry->lengthExtendedAttr,
                  (int8 *)(FileEntry + 1) + FileEntry->lengthExtendedAttr,
                  FileEntry->lengthAllocDescs);

    if ((((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->icbTag.flags & ICB_FLAG_ALLOC_MASK) ==
        ICB_FLAG_AD_IN_ICB)
    {

        if ((l = (uint32)(FileInfo->Dloc->DataLoc.Length)))
        {

            int8 *tmp_buff = (int8 *)MyAllocatePool__(NonPagedPool, l);
            if (!tmp_buff)
            {
                MyFreePool__(ExFileEntry);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            if (!NT_SUCCESS(status =
                                UDFReadFile__(IrpContext, Vcb, FileInfo, 0, l, FALSE, tmp_buff)) ||
                !NT_SUCCESS(status = UDFResizeFile__(IrpContext, Vcb, FileInfo, 0)))
            {
                MyFreePool__(ExFileEntry);
                MyFreePool__(tmp_buff);
                return status;
            }
            FileInfo->Dloc->FELoc.Length = FileInfo->Dloc->DataLoc.Offset = NewLength;
            FileInfo->Dloc->FELoc.Modified = FileInfo->Dloc->DataLoc.Modified = TRUE;
            MyFreePool__(FileInfo->Dloc->FileEntry);
            FileInfo->Dloc->FileEntry = (tag *)ExFileEntry;
            /* The data goes back after the longer Extended FE header. Resize
             * decides whether it still fits in the ICB, and places it, from
             * FileEntryLen, so that must already be the new length; data
             * that no longer fits then moves to an extent. */
            FileInfo->Dloc->FileEntryLen = NewLength;
            if (!NT_SUCCESS(status = UDFResizeFile__(IrpContext, Vcb, FileInfo, l)) ||
                !NT_SUCCESS(status = UDFWriteFile__(IrpContext,
                                                    Vcb,
                                                    FileInfo,
                                                    0,
                                                    l,
                                                    FALSE,
                                                    tmp_buff,
                                                    &WrittenBytes)))
            {
                MyFreePool__(ExFileEntry);
                MyFreePool__(tmp_buff);
                return status;
            }
            MyFreePool__(tmp_buff);
        }
        else
        {
            FileInfo->Dloc->FELoc.Length = FileInfo->Dloc->DataLoc.Offset = NewLength;
            FileInfo->Dloc->FELoc.Modified = FileInfo->Dloc->DataLoc.Modified = TRUE;
            MyFreePool__(FileInfo->Dloc->FileEntry);
            FileInfo->Dloc->FileEntry = (tag *)ExFileEntry;
        }
    }
    else
    {
        FileInfo->Dloc->FELoc.Length = FileInfo->Dloc->AllocLoc.Offset = NewLength;
        FileInfo->Dloc->FELoc.Modified = FileInfo->Dloc->AllocLoc.Modified = TRUE;
        MyFreePool__(FileInfo->Dloc->FileEntry);
        FileInfo->Dloc->FileEntry = (tag *)ExFileEntry;
    }
    FileInfo->Dloc->FileEntryLen = NewLength;
    FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
    if (Vcb->minUDFReadRev < 0x0200)
        Vcb->minUDFReadRev = 0x0200;
    return STATUS_SUCCESS;
} // end UDFConvertFEToExtended()

/*
    This routine makes file almost unavailable for external callers.
    The only way to access Hidden with this routine file is OpenByIndex.
    It is usefull calling this routine to pretend file to be deleted,
    for ex. when we have UDFCleanUp__() or smth. like this in progress,
    but we want to create file with the same name.
 */
NTSTATUS
UDFPretendFileDeleted__(IN PVCB Vcb, IN PUDF_FILE_INFO FileInfo)
{
    AdPrint(("UDFPretendFileDeleted__:\n"));

    NTSTATUS RC;
    PDIR_INDEX_HDR hDirNdx = UDFGetDirIndexByFileInfo(FileInfo);
    if (!hDirNdx)
        return STATUS_CANNOT_DELETE;
    PDIR_INDEX_ITEM DirNdx = UDFDirIndex(hDirNdx, FileInfo->Index);
    if (!DirNdx)
        return STATUS_CANNOT_DELETE;

    // we can't hide file that is not marked as deleted
    RC = UDFDoesOSAllowFilePretendDeleted__(FileInfo);
    if (!NT_SUCCESS(RC))
        return RC;

    AdPrint(("UDFPretendFileDeleted__: set UDF_FI_FLAG_FI_INTERNAL\n"));

    DirNdx->FI_Flags |= UDF_FI_FLAG_FI_INTERNAL;
    if (DirNdx->FName.Buffer)
    {
        MyFreePool__(DirNdx->FName.Buffer);
        DirNdx->FName.Buffer = NULL;
        DirNdx->FName.Length = DirNdx->FName.MaximumLength = 0;
    }
    return STATUS_SUCCESS;
} // end UDFPretendFileDeleted__()
