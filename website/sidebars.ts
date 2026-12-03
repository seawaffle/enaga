// SPDX-License-Identifier: MIT
import type { SidebarsConfig } from '@docusaurus/plugin-content-docs';

const sidebars: SidebarsConfig = {
  docsSidebar: [
    'intro',
    {
      type: 'category', label: 'For owners', collapsed: false,
      link: { type: 'doc', id: 'owners/index' },
      items: ['owners/install', 'owners/menu', 'owners/apps', 'owners/copying-apps', 'owners/usb', 'owners/going-back', 'owners/faq'],
    },
    {
      type: 'category', label: 'For developers', collapsed: false,
      link: { type: 'doc', id: 'developers/index' },
      items: ['developers/first-app', 'developers/emulator', 'developers/debug-port', 'developers/publishing'],
    },
  ],
};

export default sidebars;
