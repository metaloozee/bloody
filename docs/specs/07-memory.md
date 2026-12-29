# 07 · Saved memory

The chief saves the two onboarding answers as preferences. Open **Settings → Memory** on a bot to view, add or forget its saved items. Each bot can hold 64 entries of up to 2,000 UTF-8 bytes each. Use **Use in every conversation** for general preferences. Up to four entries can apply to every request, including the chief’s onboarding preferences.

Selection uses the owning bot’s memory, including in its own side threads. Work for another bot uses no saved memory, and nothing can be saved there. A specialist starts with an empty collection. Alongside the general preferences, the service selects up to four relevant items by case-insensitive overlap of distinct terms in the first 4,096 UTF-8 bytes of the request. The most recent entry wins a tie. Onboarding and managing memory happen locally. Selected items reach the bot’s provider as reference data on model-backed turns.

Forget an item while the bot and its side threads are idle. Bloody removes it from future memory selection and retires existing sessions for those conversations. Confirm a fresh session in each affected conversation when you resume work. A new session gets none of the messages from before. Local conversation history, the retained preview snapshot and the provider’s own records can still contain the information.
