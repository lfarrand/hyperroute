// SPDX-License-Identifier: AGPL-3.0-or-later
// Run with Node 22+ from the repository root. No upstream code is executed.
const fs = require('node:fs');
const path = require('node:path');
const {execFileSync} = require('node:child_process');
const sha = data => require('node:crypto').createHash('sha256').update(data).digest('hex');
const revision = 'edf8f7e9ab1a8eb560bf2349111d30d31514acca';
const record = 'bench/sweeps/2026-12-29_ai-train-m5max-mlx-lora/results.json';
const review = JSON.parse(execFileSync('git', ['show', revision + ':' + record])).review_only;
const raw = JSON.stringify(review, null, 2) + '\n';
const destination = path.resolve(process.env.HR_AI_HOME, 'sources');
if (!path.relative(process.cwd(), destination).startsWith('..' + path.sep) &&
    !path.isAbsolute(path.relative(process.cwd(), destination))) throw Error('Use external storage');
if (sha(raw) !== '9909b0a7f758c4e3efae0f91061dd8d39f769c27649b7c3af1132927dc4ca2c0') {
    throw Error('Unexpected review');
}
const queue = Object.entries(review).flatMap(([key, source]) =>
    Object.entries(source.files).map(([file, hash]) => ({
        file: path.join(destination, key, file), hash,
        url: 'https://raw.githubusercontent.com/' + source.repository + '/' + source.revision + '/' + file,
    })));
async function worker() {
    while (queue.length) {
        const {file, hash, url} = queue.shift();
        if (!fs.existsSync(file)) {
            const response = await fetch(url, {redirect: 'error', signal: AbortSignal.timeout(60000)});
            if (!response.ok) throw Error(url + ' ' + response.status);
            const bytes = Buffer.from(await response.arrayBuffer());
            if (sha(bytes) !== hash) throw Error('Changed source ' + url);
            fs.mkdirSync(path.dirname(file), {recursive: true});
            fs.writeFileSync(file, bytes, {flag: 'wx'});
        }
        if (sha(fs.readFileSync(file)) !== hash) throw Error('Changed local file ' + file);
    }
}
const concurrency = 4;
Promise.all(Array.from({length: concurrency}, worker)).then(() => {
    fs.writeFileSync(path.join(destination, 'review.json'), raw);
    console.log('Verified inventory', sha(raw));
});
