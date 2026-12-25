// SPDX-License-Identifier: GPL-2.0-only
import { readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import path from 'node:path';
const require=createRequire(path.join(process.env.RUNNER_TEMP,'browser/package.json'));
const {chromium}=require('playwright');
const out=process.argv[2];const {url}=JSON.parse(readFileSync(path.join(out,'browser-input.json'),'utf8'));
const browser=await chromium.launch({headless:true});
const page=await browser.newPage({viewport:{width:412,height:860},locale:'en-US'});
const result={};
try {
  const start=performance.now();
  const response=await page.goto(url,{waitUntil:'domcontentloaded',timeout:180000});
  if(response.status()!==200)throw Error('Local browser did not receive HTML');
  result.htmlSeconds=(performance.now()-start)/1000;
  await page.locator('#root button:visible').first().waitFor({state:'visible',timeout:180000});
  if(new URL(page.url()).searchParams.has('token'))throw Error('Token exchange did not redirect');
  result.renderedSeconds=(performance.now()-start)/1000;
  result.visibleButtons=await page.locator('#root button:visible').count();
  result.authenticated=true;
} finally {
  await page.screenshot({path:path.join(out,'dsh-browser.png')}).catch(()=>{});
  writeFileSync(path.join(out,'browser-result.json'),JSON.stringify(result));
  await browser.close();
}
