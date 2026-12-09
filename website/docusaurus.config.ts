// SPDX-License-Identifier: MIT
// Enaga's site, published at https://seawaffle.github.io/enaga/ by .github/workflows/site.yml.
import { themes as prismThemes } from 'prism-react-renderer';
import type { Config } from '@docusaurus/types';
import type * as Preset from '@docusaurus/preset-classic';

const config: Config = {
  title: 'Enaga',
  tagline: 'Replacement firmware that turns the Sonicware SmplTrek into a platform for apps',
  favicon: 'img/icon.png',

  future: {
    v4: true,
  },

  url: 'https://seawaffle.github.io',
  baseUrl: '/enaga/',
  trailingSlash: true,

  organizationName: 'seawaffle',
  projectName: 'enaga',

  onBrokenLinks: 'throw',

  i18n: {
    defaultLocale: 'en',
    locales: ['en'],
  },

  stylesheets: [
    {
      href: 'https://fonts.googleapis.com/css2?family=Geologica:wght@300..700&family=IBM+Plex+Mono:wght@400;500&display=swap',
      type: 'text/css',
    },
  ],

  presets: [
    [
      'classic',
      {
        docs: {
          sidebarPath: './sidebars.ts',
          routeBasePath: 'docs',
          editUrl: 'https://github.com/seawaffle/enaga/tree/main/website/',
        },
        blog: false,
        theme: {
          customCss: './src/css/custom.css',
        },
      } satisfies Preset.Options,
    ],
  ],

  themeConfig: {
    colorMode: {
      defaultMode: 'light',
      respectPrefersColorScheme: true,
    },
    navbar: {
      title: 'Enaga',
      // tools/logo.py draws these: outlined for the light theme, as drawn for the dark one.
      logo: { alt: 'Enaga', src: 'img/logo.svg', srcDark: 'img/logo-dark.svg', width: 34, height: 32 },
      items: [
        { to: '/docs/users/', label: 'For users', position: 'left', activeBaseRegex: '/docs/(users/)?($|intro|users)' },
        { to: '/docs/developers/', label: 'For developers', position: 'left', activeBaseRegex: '/docs/developers/' },
        { href: 'pathname:///enaga/try/', label: 'Try', position: 'left' },
        { href: 'pathname:///enaga/apps/', label: 'Apps', position: 'left' },
        { href: 'pathname:///enaga/connect/', label: 'Connect', position: 'left' },
        { href: 'https://github.com/seawaffle/enaga', label: 'GitHub', position: 'right' },
      ],
    },
    footer: {
      links: [
        {
          title: 'For users',
          items: [
            { label: 'Install', to: '/docs/users/install/' },
            { label: 'The menu and settings', to: '/docs/users/menu/' },
            { label: 'Get apps', to: '/docs/users/apps/' },
            { label: 'Going back', to: '/docs/users/going-back/' },
            { label: 'FAQ', to: '/docs/users/faq/' },
          ],
        },
        {
          title: 'For developers',
          items: [
            { label: 'Your first app', to: '/docs/developers/first-app/' },
            { label: 'API reference', href: 'https://github.com/seawaffle/enaga/blob/main/docs/api.md' },
            { label: 'Testing without a unit', to: '/docs/developers/emulator/' },
            { label: 'The debug port', to: '/docs/developers/debug-port/' },
          ],
        },
        {
          title: 'Project',
          items: [
            { label: 'GitHub', href: 'https://github.com/seawaffle/enaga' },
            { label: 'Releases', href: 'https://github.com/seawaffle/enaga/releases' },
            { label: 'smpltrek-re', href: 'https://github.com/seawaffle/smpltrek-re' },
          ],
        },
      ],
      copyright:
        'Enaga is free software under the MIT licence. Unofficial: not by, affiliated with or supported by Sonicware. ' +
        "SmplTrek, Lofi-12 XT and CyDrums are Sonicware's products; Enaga contains none of Sonicware's firmware." +
        // The screen's 16 greys, which the site is drawn in.
        '<div class="ramp" aria-hidden="true">' +
        Array.from({ length: 16 }, (_, i) => `<span style="background: var(--g${i})"></span>`).join('') +
        '</div>',
    },
    prism: {
      theme: prismThemes.oneLight,
      darkTheme: prismThemes.oneDark,
      additionalLanguages: ['bash', 'cpp', 'python'],
    },
  } satisfies Preset.ThemeConfig,
};

export default config;
