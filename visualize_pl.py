import pandas as pd 
import matplotlib.pyplot as plt 


df = pd.read_csv("results.csv")


df['packet_loss'] = 100-df['pdr']
#print(df['packet_loss'])
mean_loss = df.groupby('qlearning')['packet_loss'].mean()
pivoted = df.pivot_table(index='seed', columns='qlearning', values='packet_loss')

fig, ax = plt.subplots(figsize=(10, 6))
pivoted.plot(ax=ax, marker='o')
ax.set_xlabel('Seed')
ax.set_ylabel('Packet Loss')
ax.set_title('Packet Loss by Q-Learning and Seed')
plt.savefig("Q_Pl_each_seed.jpg")
plt.figure(figsize=(10,6))
plt.grid(True)
plt.bar(x=mean_loss.index,height=mean_loss.values)
plt.title("Mean packet loss")
plt.xlabel("Q-Learning")
plt.ylabel("Packet Loss")

plt.savefig("Q_Pl_mean.jpg")