// SPDX-License-Identifier: MIT
import type { SidebarsConfig } from '@docusaurus/plugin-content-docs';

const sidebars: SidebarsConfig = {
  docsSidebar: [
    'intro',
    {
      type: 'category', label: 'For users', collapsed: false,
      link: { type: 'doc', id: 'users/index' },
      items: ['users/install', 'users/menu', 'users/apps', 'users/copying-apps', 'users/usb', 'users/stock', 'users/going-back', 'users/faq'],
    },
    {
      type: 'category', label: 'For developers', collapsed: false,
      link: { type: 'doc', id: 'developers/index' },
      items: ['developers/first-app', 'developers/emulator', 'developers/debug-port', 'developers/cl6x', 'developers/publishing'],
    },
  ],
};

export default sidebars;
