// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Puts the website's screenshots in place (site/, umbrielaudio.com).
//
// The site shows the same pictures as the user guide. They live once, in docs/images, rendered from the real editor
// (docs/images/README.md). This copies the ones the site uses into site/images, which is git-ignored, and fails if
// one is missing. Cloudflare Pages runs it as the site's build command (output directory: site); locally:
//
//     node tools/site.js --open     copy the pictures, then open the page in the default browser
//
// Node only, no packages, so it runs the same on Cloudflare's build image and on a developer's machine.

'use strict';

const fs = require('fs');
const path = require('path');
const { spawn } = require('child_process');

const root = path.dirname(__dirname);
const from = path.join(root, 'docs', 'images');
const site = path.join(root, 'site');
const to = path.join(site, 'images');

// editor.png is the whole editor; one page-<station>.png per tab of the site's signal chain (site/site.js).
const stations = ['input', 'comp', 'envfilter', 'split', 'ampcab', 'eq', 'translate', 'output'];
const names = ['editor', ...stations.map((s) => 'page-' + s)];

fs.mkdirSync(to, { recursive: true });
for (const name of names)
{
    const source = path.join(from, name + '.png');
    if (!fs.existsSync(source))
    {
        console.error('Missing screenshot: ' + source + ' (see docs/images/README.md)');
        process.exit(1);
    }
    fs.copyFileSync(source, path.join(to, name + '.png'));
}
console.log('Copied ' + names.length + ' screenshots into site/images');

if (process.argv.includes('--open'))
{
    const page = path.join(site, 'index.html');
    const [command, args] = process.platform === 'win32' ? ['cmd', ['/c', 'start', '', page]]
                          : process.platform === 'darwin' ? ['open', [page]]
                          : ['xdg-open', [page]];
    spawn(command, args, { detached: true, stdio: 'ignore' }).unref();
}
