// SPDX-License-Identifier: MIT
import type { ReactNode } from 'react';
import Link from '@docusaurus/Link';
import useBaseUrl from '@docusaurus/useBaseUrl';
import Layout from '@theme/Layout';
import ThemedImage from '@theme/ThemedImage';
import styles from './index.module.css';

const screens = [
  { file: 'menu', alt: "Enaga's menu: Synth, Tone, Sampler, Recorder and Widgets, each with its icon", caption: 'The menu, on F1 + POWER: the apps on the card' },
  { file: 'synth', alt: 'The Synth app editing oscillator 1: wave, width, semitones and fine tune on knobs A to D', caption: 'Synth, an eight-voice virtual analogue' },
  { file: 'sampler', alt: 'The Sampler app with pad 1 empty, and start, end, pitch and level on knobs A to D', caption: 'Sampler, a WAV file on each pad' },
  { file: 'recorder', alt: 'The Recorder app, ready to record in 24-bit, with input meters', caption: 'Recorder, the input to WAV files' },
];

function Screen({ file, alt, caption }: { file: string; alt: string; caption: string }): ReactNode {
  return (
    <figure className={styles.figure}>
      <img className="screen" src={useBaseUrl(`/img/screens/${file}.png`)} alt={alt} width={128} height={128} />
      <figcaption>{caption}</figcaption>
    </figure>
  );
}

export default function Home(): ReactNode {
  return (
    <Layout description="Enaga: replacement firmware that turns the Sonicware SmplTrek into a platform for apps. Unofficial.">
      <header className={styles.hero}>
        <div className={styles.brand}>
          <ThemedImage
            className={styles.logo}
            alt=""
            sources={{ light: useBaseUrl('/img/logo-large.svg'), dark: useBaseUrl('/img/logo-large-dark.svg') }}
            width={99}
            height={84}
          />
          <h1 className={styles.title}>Enaga</h1>
        </div>
        <p className={styles.tagline}>
          Replacement firmware that turns the Sonicware SmplTrek into a platform for apps. An app is a whole
          instrument, and it runs from the SD card.
        </p>
        <p className={styles.small}>Unofficial: not by, affiliated with or supported by Sonicware. Early development.</p>
        <div className={styles.buttons}>
          <Link className="button button--primary button--lg" to="/docs/users/">I have a SmplTrek</Link>
          <Link className="button button--secondary button--lg" to="/docs/developers/first-app/">I want to write an app</Link>
        </div>
      </header>
      <section className={styles.screens} aria-label="Screens">
        {screens.map((s) => <Screen key={s.file} {...s} />)}
      </section>
      <main className={styles.points}>
        <div>
          <h2>Try it without risk</h2>
          <p>
            Install it with the unit's own SYSTEM UPDATE. Going back is the same update with Sonicware's file: Enaga
            never changes the bootloader or the sounds in flash. Sonicware's own firmware starts from Enaga's menu, from
            its update file on the card, and switching it off brings Enaga back. An app that crashes is stopped, and Enaga carries on.
          </p>
        </div>
        <div>
          <h2>Apps from your browser</h2>
          <p>
            Plug the unit in by USB and open the <Link to="pathname:///enaga/apps/">Apps</Link> page in Chrome or
            Edge. Try an app straight from the page, or install it to the card.{' '}
            <Link to="pathname:///enaga/connect/">Connect</Link> shows the unit's screen and lets you play it from the
            computer. No unit yet? <Link to="pathname:///enaga/try/">Try</Link> the apps in the browser.
          </p>
        </div>
        <div>
          <h2>C++ on the whole machine</h2>
          <p>
            A 372 MHz floating-point DSP, about 124 MB for your app, the 128 × 128 screen, every key, 15 pressure
            pads, five encoders, audio in and out, MIDI, USB. One class per app; the SDK and compiler come with each
            release.
          </p>
        </div>
      </main>
    </Layout>
  );
}
