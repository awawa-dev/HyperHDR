# Code of Conduct & Project Rules

## 1. Professional Expectations
This is a free, open-source project maintained by volunteers in their spare time. To keep the project sustainable, we require all participants to adhere to basic professional etiquette:
* **Start with a greeting.** A simple "hello" goes a long way.
* **Be respectful to everyone.** No insults, harassment or discrimination.
* **No demanding attitudes.** We do not have an SLA. Do not use terms like "URGENT", "ASAP", or "CRITICAL". Such issues will be closed immediately.
* **Respect our time.** If you act with entitlement, you will be ignored or banned. We are here to develop software, not to provide 24/7 personal support.

## 2. Hardware Compatibility & Support
We provide a list of recommended hardware and verified LED drivers for a reason: [Wiki](https://wiki.hyperhdr.eu/). 
* **Unsupported Hardware:** If you choose to use hardware or drivers outside of our recommended specifications, you are responsible for your own troubleshooting.
* **Testing Constraints:** We can only diagnose problems that can be reproduced on our verified test environments. If we don't own your specific hardware, usually we cannot help you, unless you are willing to test fixes yourself.
* **"Won't Fix":** Issues caused by ignoring hardware recommendations will be closed as "Unsupported".

## 3. Policy on AI-Assisted Content
AI tools are allowed, but **you** are responsible for everything you post.
* **Facts, not theories:** Report what you observed on your own setup, with logs and steps. Do not present an AI's guess about the cause as a fact.
* **No Hallucinations:** AI models still invent settings, features and bugs that do not exist here. Check their claims against our [Wiki](https://wiki.hyperhdr.eu/) first.
* **No endless debates:** If you treat AI "advice" as more reliable than our documentation or the maintainers, the conversation will be terminated.
* **Pull requests:** Open an issue first and wait for approval, except for small fixes. Tell us if AI wrote a significant part of the code, and how and on what hardware you tested it. You must understand the change, be able to answer questions about it, and have the right to submit it under the MIT license.
* **We may do it our way:** A pull request may be treated as a description of the problem and solved differently. A confirmed bug and a test on real hardware are often more valuable to us than the code itself.

## 4. Technical Requirements for Support
We cannot help if we are missing data. If your report lacks the following, it will be closed without investigation:
* **Detailed Environment:** Full hardware and software configuration.
* **Complete Logs:** We require the **WHOLE log**, not just snippets you deem "relevant". Only remove private data (keys, tokens, passwords).
* **Visuals:** Screenshots of the **video live preview** are mandatory for any LED rendering issues.
* **Reproducibility:** Clear, step-by-step instructions to reproduce the issue on recommended hardware.
* **Security issues:** Do not report them publicly. Use the "Report a vulnerability" button in the [Security tab](https://github.com/awawa-dev/HyperHDR/security).

## 5. Search Before You Ask
Most questions are already answered in our [Wiki](https://wiki.hyperhdr.eu/) and [Discussions](https://github.com/awawa-dev/HyperHDR/discussions). 

## 6. Feature Requests, Pull Requests & Sponsoring
HyperHDR is a hobby project. It has been developed for years by a home cinema and ambient lighting enthusiast, primarily for her personal use. It is not a commercial product and was never meant to make money.
* **Time is limited:** It has to be shared between HyperHDR and [many related projects](https://github.com/awawa-dev?tab=repositories), such as HyperSerialESP32, HyperSerialPico, HyperSPI and Hyperk. Every pull request has to be read, understood and tested, and AI tools now produce them faster than one person can review them. Some will wait, and some will be closed.
* **What gets in:** A change has to fit the project, or we have to understand that it will really be useful to other users. "It works for me" is a good start, but not enough.
* **You don't have to write code:** Describe what you need and why and, if you can, offer to test it on your hardware. This often leads to the goal faster than a pull request.
* **Sponsoring is voluntary support, not a purchase:** It may help a feature to be tested and added a bit sooner, if the maintainer finds no reason against it, but it does not buy a feature, a deadline or personal support. Bug and security fixes never depend on it.
* **No API keys or AI tokens:** Please never send us keys or access to your accounts.

## Consequences
To maintain a productive environment, we reserve the right to:
1. **Close** any issue or PR that violates these rules.
2. **Lock** discussions that become unproductive or demanding.
3. **Ban** users who demonstrate a pattern of entitlement or disrespect, or repeatedly ignore these rules.

**By participating in this project, you acknowledge these rules. If you disagree with this approach, feel free to fork the code and maintain it according to your own standards.**
